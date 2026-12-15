#include "platform/windows/material/materials/liquid-glass-studio.h"
#include "platform/windows/material/studio-shape.h"
#include "material-shader-bytecode.h"
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// 新液态玻璃 (liquid-glass-studio) on a real D3D11 WARP device: no HWND, capture,
// DLL or compositor. The constants are built by the same studio-shape.h code the
// engine uses. `--dump <directory> [background.bmp]` also writes composited BMPs for
// inspection; the optional background is a 704 x 704 32-bit BMP.
namespace {
template<class T> struct Com {
    T* value=nullptr;
    ~Com(){if(value)value->Release();}
    Com()=default;
    Com(const Com&)=delete;
    Com& operator=(const Com&)=delete;
    T** Out(){return &value;}
    T* operator->() const{return value;}
};
void Check(HRESULT result,const char* operation){
    if(FAILED(result))throw std::runtime_error(std::string(operation)+" HRESULT="+std::to_string(static_cast<unsigned long>(result)));
}
int failures=0;
void Expect(bool condition,const std::string& description){
    if(!condition){++failures;std::cerr<<"FAIL: "<<description<<'\n';}
}
struct Constants {
    float surfaceOrigin[2]{},surfaceSize[2]{},outputOrigin[2]{},outputSize[2]{};
    float lensOrigin[2]{},lensSize[2]{},effect[4]{};
    float sampleBoundsMin[2]{},sampleBoundsMax[2]{};
    float interaction[4]{},motion[4]{},readability[4]{},optical[4]{};
    lume_studio_shape::ShaderConstants studio;
    lume_studio_shape::ControlConstants controls;
};
static_assert(sizeof(Constants)==2368,"HLSL cbuffer packing, as GlassConstants in material_engine.cpp");
struct Pixel {std::uint8_t blue,green,red,alpha;};
static_assert(sizeof(Pixel)==4);
constexpr UINT kSize=704;
// A 400 x 300 px lens centred on the surface: x 152..552, y 202..502.
constexpr int kLeft=152,kTop=202,kWidth=400,kHeight=300,kRight=kLeft+kWidth,kBottom=kTop+kHeight;
constexpr int kMiddleX=kLeft+kWidth/2,kMiddleY=kTop+kHeight/2;
using Image=std::vector<Pixel>;
const Pixel& At(const Image& image,int x,int y){return image[static_cast<std::size_t>(y)*kSize+static_cast<std::size_t>(x)];}
Image Solid(std::uint8_t gray){return Image(kSize*kSize,Pixel{gray,gray,gray,255});}
std::string Text(const Pixel& p){
    return "BGRA="+std::to_string(p.blue)+","+std::to_string(p.green)+","+std::to_string(p.red)+","+std::to_string(p.alpha);
}
// One premultiplied channel composited over a background channel.
double Over(int channel,int alpha,int background){return channel+background*(255-alpha)/255.0;}
struct Lens {int left=kLeft,top=kTop,width=kWidth,height=kHeight;float cornerRadiusDip=0.0f;};
Constants Parameters(float dpi,const Lens& lens={},const LumeStudioSettings& settings=LumeStudioSettingsDefaults){
    Constants c;
    c.controls=lume_studio_shape::BuildControlConstants(lume_studio_shape::Sanitized(settings));
    c.surfaceSize[0]=c.surfaceSize[1]=static_cast<float>(kSize);
    c.outputSize[0]=c.outputSize[1]=static_cast<float>(kSize);
    c.lensOrigin[0]=static_cast<float>(lens.left);c.lensOrigin[1]=static_cast<float>(lens.top);
    c.lensSize[0]=static_cast<float>(lens.width);c.lensSize[1]=static_cast<float>(lens.height);
    c.effect[0]=.69f;c.effect[1]=.18f;c.effect[2]=1.10f;c.effect[3]=dpi;
    c.sampleBoundsMax[0]=c.sampleBoundsMax[1]=static_cast<float>(kSize-1);
    c.readability[0]=c.readability[1]=1.0f;
    c.optical[1]=6.0f;c.optical[2]=1.0f;
    const float radius=lume_studio_shape::LensRadius(c.lensSize[0],c.lensSize[1],lens.cornerRadiusDip,dpi);
    c.studio=lume_studio_shape::BuildShaderConstants(c.lensSize[0],c.lensSize[1],radius,dpi);
    return c;
}

class Renderer {
    Com<ID3D11Device> device_;
    Com<ID3D11DeviceContext> context_;
    Com<ID3D11VertexShader> vertex_;
    Com<ID3D11PixelShader> pixel_,frosted_;
    Com<ID3D11Buffer> constants_;
    Com<ID3D11SamplerState> sampler_;
    Com<ID3D11RasterizerState> rasterizer_;
    Com<ID3D11Texture2D> output_,staging_;
    Com<ID3D11RenderTargetView> target_;
public:
    Renderer(){
        Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,device_.Out(),nullptr,context_.Out()),"create WARP device");
        Com<ID3DBlob> code;
        Compile(lume_materials::kLiquidGlassStudioMaterial.pixelShader,"ps_5_0",code);
        namespace shaders=lume_material_bytecode;
        Expect(code->GetBufferSize()==sizeof(shaders::liquidStudio)&&
            std::memcmp(code->GetBufferPointer(),shaders::liquidStudio,sizeof(shaders::liquidStudio))==0,
            "embedded studio bytecode exactly matches a runtime compilation of the production HLSL");
        Check(device_->CreateVertexShader(shaders::vertex,sizeof(shaders::vertex),nullptr,vertex_.Out()),"create vertex shader");
        Check(device_->CreatePixelShader(shaders::liquidStudio,sizeof(shaders::liquidStudio),nullptr,pixel_.Out()),"create studio pixel shader");
        Check(device_->CreatePixelShader(shaders::frosted,sizeof(shaders::frosted),nullptr,frosted_.Out()),"create frosted pixel shader");
        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth=sizeof(Constants);buffer.Usage=D3D11_USAGE_DEFAULT;buffer.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        Check(device_->CreateBuffer(&buffer,nullptr,constants_.Out()),"create constants");
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.MaxLOD=D3D11_FLOAT32_MAX;
        Check(device_->CreateSamplerState(&sampler,sampler_.Out()),"create sampler");
        D3D11_RASTERIZER_DESC rasterizer{};
        rasterizer.FillMode=D3D11_FILL_SOLID;rasterizer.CullMode=D3D11_CULL_NONE;rasterizer.DepthClipEnable=TRUE;
        Check(device_->CreateRasterizerState(&rasterizer,rasterizer_.Out()),"create rasterizer");
        D3D11_TEXTURE2D_DESC texture{};
        texture.Width=texture.Height=kSize;texture.MipLevels=texture.ArraySize=1;
        texture.Format=DXGI_FORMAT_B8G8R8A8_UNORM;texture.SampleDesc.Count=1;
        texture.Usage=D3D11_USAGE_DEFAULT;texture.BindFlags=D3D11_BIND_RENDER_TARGET;
        Check(device_->CreateTexture2D(&texture,nullptr,output_.Out()),"create render target texture");
        Check(device_->CreateRenderTargetView(output_.value,nullptr,target_.Out()),"create render target view");
        texture.Usage=D3D11_USAGE_STAGING;texture.BindFlags=0;texture.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Check(device_->CreateTexture2D(&texture,nullptr,staging_.Out()),"create staging texture");
    }
    static void Compile(const char* source,const char* profile,Com<ID3DBlob>& code){
        Com<ID3DBlob> errors;
        const auto result=D3DCompile(source,std::strlen(source),nullptr,nullptr,nullptr,"main",
            profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.Out(),errors.Out());
        if(FAILED(result)&&errors.value)std::cerr.write(static_cast<const char*>(errors->GetBufferPointer()),
            static_cast<std::streamsize>(errors->GetBufferSize()));
        Check(result,"compile production HLSL");
    }
    // Premultiplied BGRA, as the engine hands it to the compositor.
    Image Render(const Image& input,const Constants& constants,bool frosted=false){
        D3D11_TEXTURE2D_DESC texture{};
        // With the whole mip chain, as the engine's scene texture: wide blurs read it.
        texture.Width=texture.Height=kSize;texture.MipLevels=0;texture.ArraySize=1;
        texture.Format=DXGI_FORMAT_B8G8R8A8_UNORM;texture.SampleDesc.Count=1;
        texture.Usage=D3D11_USAGE_DEFAULT;texture.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        texture.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        Com<ID3D11Texture2D> source;
        Com<ID3D11ShaderResourceView> sourceView;
        Check(device_->CreateTexture2D(&texture,nullptr,source.Out()),"create input texture");
        Check(device_->CreateShaderResourceView(source.value,nullptr,sourceView.Out()),"create input view");
        context_->UpdateSubresource(source.value,0,nullptr,input.data(),kSize*sizeof(Pixel),0);
        context_->GenerateMips(sourceView.value);
        context_->UpdateSubresource(constants_.value,0,nullptr,&constants,0,0);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(vertex_.value,nullptr,0);
        context_->PSSetShader(frosted?frosted_.value:pixel_.value,nullptr,0);
        context_->PSSetConstantBuffers(0,1,&constants_.value);
        context_->PSSetSamplers(0,1,&sampler_.value);
        context_->PSSetShaderResources(0,1,&sourceView.value);
        context_->RSSetState(rasterizer_.value);
        const D3D11_VIEWPORT viewport{0,0,static_cast<float>(kSize),static_cast<float>(kSize),0,1};
        context_->RSSetViewports(1,&viewport);
        context_->OMSetRenderTargets(1,&target_.value,nullptr);
        context_->OMSetBlendState(nullptr,nullptr,0xffffffff);
        constexpr float clear[4]{};
        context_->ClearRenderTargetView(target_.value,clear);
        context_->Draw(3,0);
        ID3D11ShaderResourceView* empty=nullptr;
        context_->PSSetShaderResources(0,1,&empty);
        context_->OMSetRenderTargets(0,nullptr,nullptr);
        context_->CopyResource(staging_.value,output_.value);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        Check(context_->Map(staging_.value,0,D3D11_MAP_READ,0,&mapped),"read rendered pixels");
        Image result(kSize*kSize);
        for(UINT y=0;y<kSize;++y)std::memcpy(result.data()+y*kSize,
            static_cast<const std::uint8_t*>(mapped.pData)+y*mapped.RowPitch,kSize*sizeof(Pixel));
        context_->Unmap(staging_.value,0);
        return result;
    }
};

void ShapeConstants(){
    static_assert(sizeof(lume_studio_shape::ShaderConstants)==2096);
    for(const float dpi:{1.f,1.25f,1.5f,2.f}){
        const auto c=Parameters(dpi);
        const int count=static_cast<int>(c.studio.contourInfo[0]);
        Expect(count>=8&&count<=lume_studio_shape::kMaxContourPoints&&count%4==0,
            "contour has four mirrored quarters within the shader's 128 points, count="+std::to_string(count));
        Expect(std::abs(c.studio.contourInfo[1]-22.0f*dpi)<0.01f,"default corner radius is 22 DIP at dpi "+std::to_string(dpi));
        Expect(std::abs(c.studio.contourPoints[0][0]-kWidth/2/dpi)<0.01f&&std::abs(c.studio.contourPoints[0][1])<0.01f&&
            c.studio.contourPoints[0][2]==0.0f,"contour starts at the right-hand midpoint in CSS px");
    }
}

// Flat grey behind the glass: body, silhouette, shadow, highlight and dark edge.
void FlatBackground(Renderer& renderer){
    const auto image=renderer.Render(Solid(128),Parameters(1.0f));
    const auto outside=At(image,10,10);
    Expect(outside.alpha==0&&outside.red==0,"nothing is drawn far from the glass, "+Text(outside));
    const auto centre=At(image,kMiddleX,kMiddleY);
    Expect(centre.alpha==255&&std::abs(centre.red-128)<=2&&std::abs(centre.green-128)<=2&&std::abs(centre.blue-128)<=2,
        "the flat middle of the glass transmits the background unchanged, "+Text(centre));
    // The shadow outline is the shape moved 10 px down. Its peak takes 0.09 = 23/255
    // off the background: on grey 128 that is black at 23/128 alpha.
    const auto below=At(image,kMiddleX,kBottom+9);
    Expect(below.red==0&&below.green==0&&below.blue==0&&below.alpha>=43&&below.alpha<=47,
        "shadow peaks 10 px below the bottom edge, "+Text(below));
    Expect(std::abs(Over(below.green,below.alpha,128)-105.5)<=1.5,"the peak composites to grey 128 - 23, "+Text(below));
    const auto above=At(image,kMiddleX,kTop-10);
    Expect(above.red==0&&above.alpha>=19&&above.alpha<=23,"shadow is weaker above the glass, "+Text(above));
    Expect(below.alpha>above.alpha+16,"shadow is offset downwards");
    // 0.09 * exp(-50 / 25) = 3/255 remains 60 px out, as in the reference.
    const auto distant=At(image,kMiddleX,kBottom+60);
    Expect(distant.alpha>=5&&distant.alpha<=7,"shadow continues 60 px below the glass, "+Text(distant));
    const auto beyond=At(image,kMiddleX,kBottom+92);
    Expect(beyond.alpha==0,"shadow has ended 92 px from the glass, inside the engine's 92 px margin, "+Text(beyond));
    // It ends along the outline, not along a rectangle around it.
    const auto beside=At(image,kRight+70,kMiddleY);
    const auto diagonal=At(image,kRight+70,kBottom+70);
    Expect(beside.alpha>0&&diagonal.alpha==0,"shadow ends rounded at the corner, "+Text(beside)+" "+Text(diagonal));
    int step=0;
    for(int offset=3;offset<100;++offset){
        step=(std::max)(step,std::abs(At(image,kMiddleX,kBottom+offset+1).alpha-At(image,kMiddleX,kBottom+offset).alpha));
        step=(std::max)(step,std::abs(At(image,kRight+offset+1,kMiddleY).alpha-At(image,kRight+offset,kMiddleY).alpha));
    }
    Expect(step<=3,"shadow fades without a step, largest alpha change per px "+std::to_string(step));
    // Top edge faces the light: glare at full strength, no dark edge.
    const auto top=At(image,kMiddleX,kTop+1);
    Expect(top.alpha==255&&top.red>220&&top.green>220&&top.blue>220,"top edge carries the bright glare, "+Text(top));
    const auto bottom=At(image,kMiddleX,kBottom-2);
    Expect(bottom.alpha==255&&bottom.red>200,"bottom edge carries the opposite glare, "+Text(bottom));
    Expect(top.red>=bottom.red,"the opposite glare is not brighter than the main one");
    // Right-hand midpoint: no glare, the dark edge on the outermost pixel. At the
    // default strength of 30 it takes the grey body (about 128) to about 100.
    const auto right=At(image,kRight-1,kMiddleY);
    const double rightGrey=right.alpha?right.green*255.0/right.alpha:255.0;
    Expect(right.alpha>150&&right.alpha<255&&rightGrey<110.0,
        "outermost pixel at the right-hand midpoint is antialiased and darkened by the dark edge, "+Text(right));
    const auto inner=At(image,kRight-4,kMiddleY);
    Expect(inner.alpha==255&&inner.green>100&&inner.green<160,"the dark edge is one pixel wide, "+Text(inner));
    // The corner outside the smooth outline belongs to the shadow, not the glass.
    const auto corner=At(image,kLeft+1,kTop+1);
    Expect(corner.red==0&&corner.alpha<40,"the bounding-box corner is outside the rounded outline, "+Text(corner));
}

// The shadow is subtracted from every channel of a coloured background.
void SubtractiveShadow(Renderer& renderer){
    const Pixel orange{50,100,200,255};
    const auto image=renderer.Render(Image(kSize*kSize,orange),Parameters(1.0f));
    const auto peak=At(image,kMiddleX,kBottom+9);
    Expect(std::abs(Over(peak.red,peak.alpha,orange.red)-177.5)<=1.5&&
        std::abs(Over(peak.green,peak.alpha,orange.green)-77.5)<=1.5&&
        std::abs(Over(peak.blue,peak.alpha,orange.blue)-27.5)<=1.5,
        "each channel loses 23 at the shadow peak, "+Text(peak));
}

void DockOuterShadow(Renderer& renderer){
    auto parameters=Parameters(1.0f);
    const Image wallpaper(kSize*kSize, Pixel{200,100,50,255});
    const auto regular=renderer.Render(wallpaper,parameters);
    parameters.controls.edge2[3]=1.f;
    const auto dock=renderer.Render(wallpaper,parameters);
    const auto shadow=At(dock,kMiddleX,kBottom+9);
    Expect(shadow.alpha>0 && shadow.red==0 && shadow.green==0 && shadow.blue==0,
        "Dock shadow carries no wallpaper color over a different foreground, "+Text(shadow));
    Expect(Text(At(dock,kMiddleX,kMiddleY))==Text(At(regular,kMiddleX,kMiddleY)),
        "neutral outer shadow preserves refraction inside the Dock");
}

// A steep horizontal ramp at the left edge: refraction pulls in brighter pixels
// from further inside, red furthest and blue least (dispersion).
void RefractionAndDispersion(Renderer& renderer){
    Image ramp(kSize*kSize);
    for(UINT y=0;y<kSize;++y)for(UINT x=0;x<kSize;++x){
        const auto value=static_cast<std::uint8_t>(std::clamp((static_cast<int>(x)-kLeft)*8,0,255));
        ramp[y*kSize+x]=Pixel{value,value,value,255};
    }
    const auto image=renderer.Render(ramp,Parameters(1.0f));
    const int x=kLeft+8;
    const auto p=At(image,x,kMiddleY);
    const int unrefracted=(x-kLeft)*8+4;
    Expect(p.alpha==255&&p.green>unrefracted+20,"the edge refracts towards the inside of the glass, "+Text(p)+
        " unrefracted "+std::to_string(unrefracted));
    Expect(p.red>p.green+3&&p.green>p.blue+3,"dispersion separates red, green and blue, "+Text(p));
    const auto flat=At(image,kLeft+40,kMiddleY);
    Expect(flat.red==flat.green&&flat.green==flat.blue,"no dispersion beyond the 20 px refraction band, "+Text(flat));
}

// The same physical lens at 200 %: the shadow is 20 px lower and reaches 180 px.
void HighDpiShadow(Renderer& renderer){
    const auto image=renderer.Render(Solid(128),Parameters(2.0f));
    const auto peak=At(image,kMiddleX,kBottom+19);
    Expect(peak.red==0&&peak.alpha>=43&&peak.alpha<=47,"at 200 % the shadow still peaks at 23/128 alpha, 20 px below, "+Text(peak));
    const auto distant=At(image,kMiddleX,kBottom+120);
    Expect(distant.alpha>=5&&distant.alpha<=7,"at 200 % the shadow continues 120 px below the glass, "+Text(distant));
    const auto beyond=At(image,kMiddleX,kBottom+184);
    Expect(beyond.alpha==0,"at 200 % the shadow has ended 184 px from the glass, "+Text(beyond));
    const auto centre=At(image,kMiddleX,kMiddleY);
    Expect(centre.alpha==255&&std::abs(centre.red-128)<=2,"at 200 % the middle still transmits unchanged, "+Text(centre));
}

// A square lens whose corners meet without an arc between them: on its diagonals
// the two corner ends are equally near, and neither may be mistaken for the far side.
void SquareDiagonals(Renderer& renderer){
    const auto image=renderer.Render(Solid(128),Parameters(2.0f,Lens{152,152,400,400,50.0f}));
    int rough=0;std::string first;
    for(int y=216;y<=488;++y)for(int x=216;x<=488;++x){
        const auto here=At(image,x,y),next=At(image,x+2,y);
        if(std::abs(here.red-next.red)>2||std::abs(here.green-next.green)>2||std::abs(here.blue-next.blue)>2){
            if(!rough++)first=std::to_string(x)+","+std::to_string(y)+" "+Text(here)+" beside "+Text(next);
        }
    }
    Expect(rough==0,"the body of a square lens is smooth, including on its diagonals, "+std::to_string(rough)+" rough pixels, first "+first);
}

// Each control of the panel reaches the picture, and the defaults are the panel's.
void Controls(Renderer& renderer){
    using lume_studio_shape::ShadowReach;
    Expect(std::abs(ShadowReach(LumeStudioSettingsDefaults)-90.0f)<0.1f,
        "the default shadow reaches 90 CSS px, got "+std::to_string(ShadowReach(LumeStudioSettingsDefaults)));
    auto settings=LumeStudioSettingsDefaults;
    settings.shadowFactor=0.0f;
    Expect(ShadowReach(settings)==0.0f,"no shadow needs no room around the glass");
    auto image=renderer.Render(Solid(128),Parameters(1.0f,{},settings));
    const auto below=At(image,kMiddleX,kBottom+9);
    Expect(below.alpha==0,"shadow strength 0 draws nothing outside the glass, "+Text(below));
    const auto centre=At(image,kMiddleX,kMiddleY);
    Expect(centre.alpha==255&&std::abs(centre.red-128)<=2,"the body is unchanged without a shadow, "+Text(centre));

    settings=LumeStudioSettingsDefaults;
    settings.shadowFactor=100.0f;settings.shadowExpand=100.0f;settings.shadowX=20.0f;
    Expect(ShadowReach(settings)==lume_studio_shape::kMaxShadowReach,"the room for the shadow is capped");
    settings.shadowExpand=25.0f;settings.shadowX=0.0f;settings.shadowY=10.0f;
    image=renderer.Render(Solid(128),Parameters(1.0f,{},settings));
    Expect(At(image,kMiddleX,kTop-10).alpha>At(image,kMiddleX,kBottom+9).alpha+40,
        "shadow position y 10 moves the shadow above the glass, and strength 100 darkens it, "+
        Text(At(image,kMiddleX,kTop-10))+" "+Text(At(image,kMiddleX,kBottom+9)));

    settings=LumeStudioSettingsDefaults;
    settings.tintRed=255.0f;settings.tintGreen=0.0f;settings.tintBlue=0.0f;settings.tintAlpha=0.5f;
    image=renderer.Render(Solid(128),Parameters(1.0f,{},settings));
    const auto tinted=At(image,kMiddleX,kMiddleY);
    // The reference mixes the tint in at 0.8 of its alpha: 128 * 0.6 + 255 * 0.4 and 128 * 0.6.
    Expect(tinted.alpha==255&&std::abs(tinted.red-179)<=2&&std::abs(tinted.green-77)<=2&&std::abs(tinted.blue-77)<=2,
        "a half red tint colours the body, "+Text(tinted));

    settings=LumeStudioSettingsDefaults;
    settings.glareFactor=0.0f;settings.fresnelFactor=0.0f;
    image=renderer.Render(Solid(128),Parameters(1.0f,{},settings));
    const auto top=At(image,kMiddleX,kTop+1);
    Expect(top.alpha==255&&top.red<170,"without glare and reflection the top edge stays grey, "+Text(top));

    // The light turned a quarter: the bright edges are the sides.
    settings=LumeStudioSettingsDefaults;
    settings.glareAngle=90.0f;
    image=renderer.Render(Solid(128),Parameters(1.0f,{},settings));
    const auto turnedTop=At(image,kMiddleX,kTop+1);
    const auto defaults=renderer.Render(Solid(128),Parameters(1.0f));
    Expect(turnedTop.red+40<At(defaults,kMiddleX,kTop+1).red,"turning the light 90 degrees takes the glare off the top edge, "+Text(turnedTop));
    const int side=(std::max)(At(image,kLeft+1,kMiddleY).red*255/(std::max)(1,static_cast<int>(At(image,kLeft+1,kMiddleY).alpha)),
        At(image,kRight-2,kMiddleY).red*255/(std::max)(1,static_cast<int>(At(image,kRight-2,kMiddleY).alpha)));
    Expect(side>200,"and puts it on a side edge, brightest side "+std::to_string(side));

    settings=LumeStudioSettingsDefaults;
    settings.darkEdgeFactor=0.0f;
    image=renderer.Render(Solid(128),Parameters(1.0f,{},settings));
    const auto right=At(image,kRight-1,kMiddleY);
    Expect(right.alpha>150&&right.green*255.0/right.alpha>100.0,"dark edge strength 0 leaves the right edge undarkened, "+Text(right));

    // A wide blur flattens a fine grid; the default radius 1 keeps it.
    Image grid(kSize*kSize);
    for(UINT y=0;y<kSize;++y)for(UINT x=0;x<kSize;++x){
        const std::uint8_t value=(x/6+y/6)%2?230:30;grid[y*kSize+x]=Pixel{value,value,value,255};
    }
    const auto sharp=renderer.Render(grid,Parameters(1.0f));
    settings=LumeStudioSettingsDefaults;
    settings.blurRadius=40.0f;
    image=renderer.Render(grid,Parameters(1.0f,{},settings));
    const auto contrast=[](const Image& picture){
        int low=255,high=0;
        for(int y=kMiddleY-20;y<kMiddleY+20;++y)for(int x=kMiddleX-20;x<kMiddleX+20;++x){
            low=(std::min)(low,static_cast<int>(At(picture,x,y).green));high=(std::max)(high,static_cast<int>(At(picture,x,y).green));
        }
        return high-low;
    };
    const int sharpRange=contrast(sharp),blurredRange=contrast(image);
    Expect(sharpRange>150&&blurredRange<24,"blur radius 40 flattens a 6 px grid, contrast "+
        std::to_string(sharpRange)+" at the default and "+std::to_string(blurredRange)+" blurred");
}

// The outlines without a contour: the island (profile 5) and the ring (radial wheel).
void OtherOutlines(Renderer& renderer){
    // A floating capsule, 400 x 80.
    auto island=Parameters(1.0f,Lens{152,312,400,80,0.0f});
    island.optical[1]=-1.0f;island.studio={};island.studio.contourInfo[1]=40.0f;
    auto image=renderer.Render(Solid(128),island);
    const auto middle=At(image,kMiddleX,352);
    Expect(middle.alpha==255&&std::abs(middle.red-128)<=30,"the island has a glass body, "+Text(middle));
    const auto end=At(image,152+3,312+3);
    Expect(end.red==0&&end.alpha<60,"the island ends in a round cap, "+Text(end));
    const auto under=At(image,kMiddleX,312+80+9);
    Expect(under.red==0&&under.alpha>=30,"the island carries the shadow, "+Text(under));
    Expect(At(image,10,10).alpha==0,"nothing is drawn far from the island");

    // A ring: outer radius 160 (the lens includes 8 px of room), inner radius 76.
    auto ring=Parameters(1.0f,Lens{176,176,352,352,0.0f});
    ring.optical[0]=76.0f;ring.studio={};ring.studio.contourInfo[1]=160.0f;
    ring.controls.blur[2]=ring.controls.blur[3]=0.0f;
    image=renderer.Render(Solid(128),ring);
    const auto hole=At(image,352,352);
    Expect(hole.alpha==0,"the middle of the ring is empty, "+Text(hole));
    const auto band=At(image,352+118,352);
    Expect(band.alpha==255&&std::abs(band.red-128)<=30,"the band of the ring is glass, "+Text(band));
    const auto outside=At(image,352+175,352);
    Expect(outside.alpha==0,"the ring has no shadow around it, "+Text(outside));
}

// A busy desktop stand-in: colour gradient, grid, bars and a bright disc.
// 磨砂玻璃 as a whole-widget pane. tinted: with its three controls (0..1);
// without them the shader keeps the frost that overlays of a liquid glass use.
Constants FrostParameters(float dpi,const Lens& lens,float tint,float blur,float brightness,bool tinted=true){
    Constants c=Parameters(dpi,lens);
    c.effect[0]=-1.0f;c.effect[2]=-22.0f*dpi;c.optical[1]=1.0f;
    if(tinted){c.motion[0]=tint;c.motion[1]=blur;c.motion[2]=brightness;c.motion[3]=1.0f;}
    return c;
}
void FrostedTint(Renderer& renderer){
    const Pixel orange{30,120,225,255},blue{200,60,30,255};
    const Image flat(kSize*kSize,orange);
    const auto old=At(renderer.Render(flat,FrostParameters(1.0f,{},0,0,0,false),true),kMiddleX,kMiddleY);
    Expect(old.alpha==255&&std::abs(old.red-225*.58)<2.5&&std::abs(old.blue-30*.58)<2.5,"frost without controls scales the backdrop: "+Text(old));
    const auto now=At(renderer.Render(flat,FrostParameters(1.0f,{},.7f,.6f,.5f),true),kMiddleX,kMiddleY);
    Expect(now.alpha==255&&now.red>now.green+60&&now.green>now.blue+40&&now.red>old.red+30,
        "tinted frost keeps the wallpaper's hue and is lighter: "+Text(now));
    Image split(kSize*kSize);
    for(int y=0;y<static_cast<int>(kSize);++y)for(int x=0;x<static_cast<int>(kSize);++x)
        split[static_cast<std::size_t>(y)*kSize+static_cast<std::size_t>(x)]=x<kMiddleX?blue:orange;
    const auto gap=[](const Image& image){
        const auto& a=At(image,kLeft+40,kMiddleY);const auto& b=At(image,kRight-40,kMiddleY);
        return std::abs(a.red-b.red)+std::abs(a.blue-b.blue);
    };
    const int even=gap(renderer.Render(split,FrostParameters(1.0f,{},1.0f,.6f,.5f),true));
    const int kept=gap(renderer.Render(split,FrostParameters(1.0f,{},0.0f,0.0f,.5f),true));
    Expect(even<kept,"colour pick-up evens the pane out: "+std::to_string(even)+" < "+std::to_string(kept));
    const auto dim=At(renderer.Render(flat,FrostParameters(1.0f,{},.7f,.6f,0.0f),true),kMiddleX,kMiddleY);
    const auto light=At(renderer.Render(flat,FrostParameters(1.0f,{},.7f,.6f,1.0f),true),kMiddleX,kMiddleY);
    Expect(light.red>dim.red+20,"brightness lightens the pane: "+Text(dim)+" -> "+Text(light));
}
// A wallpaper of one colour family: a diagonal gradient with soft shapes.
Image Wallpaper(int kind){
    static const double colours[3][2][3]={{{0.98,0.55,0.12},{0.80,0.30,0.05}},{{0.10,0.62,0.66},{0.03,0.36,0.42}},{{0.30,0.22,0.62},{0.06,0.07,0.22}}};
    Image image(kSize*kSize);
    for(int y=0;y<static_cast<int>(kSize);++y)for(int x=0;x<static_cast<int>(kSize);++x){
        const double u=x/static_cast<double>(kSize),v=y/static_cast<double>(kSize);
        double mix=std::clamp(0.5*(u+v)+0.12*std::sin(u*9.0)*std::cos(v*7.0),0.0,1.0);
        const double dx=x-470.0,dy=y-230.0,sun=dx*dx+dy*dy<120.0*120.0?0.35:0.0;
        if(std::fmod(u*6.0+v*3.0,1.0)<0.08)mix=std::clamp(mix-0.25,0.0,1.0);
        double rgb[3];
        for(int c=0;c<3;++c)rgb[c]=colours[kind][0][c]*(1-mix)+colours[kind][1][c]*mix+sun*(1.0-colours[kind][0][c]);
        const auto byte=[](double value){return static_cast<std::uint8_t>(std::clamp(value,0.0,1.0)*255.0+0.5);};
        image[static_cast<std::size_t>(y)*kSize+static_cast<std::size_t>(x)]=Pixel{byte(rgb[2]),byte(rgb[1]),byte(rgb[0]),255};
    }
    return image;
}
Image Scene(int variant){
    Image image(kSize*kSize);
    for(int y=0;y<static_cast<int>(kSize);++y)for(int x=0;x<static_cast<int>(kSize);++x){
        double r,g,b;
        if(variant==1){r=g=b=0.93;}
        else if(variant==2){r=0.06;g=0.07;b=0.10;}
        else{
            const double u=x/static_cast<double>(kSize),v=y/static_cast<double>(kSize);
            r=0.20+0.70*u;g=0.25+0.45*v;b=0.85-0.55*u*v;
        }
        const bool grid=x%44<2||y%44<2;
        if(grid){const double line=variant==1?0.25:0.95;r=r*0.4+line*0.6;g=g*0.4+line*0.6;b=b*0.4+line*0.6;}
        if(y>300&&y<330&&x>60&&x<640&&(x/36)%2==0){r=0.98;g=0.82;b=0.20;}
        if(y>380&&y<392&&x>100&&x<600){r=g=b=variant==1?0.1:1.0;}
        const double dx=x-250.0,dy=y-250.0;
        if(dx*dx+dy*dy<36.0*36.0){r=1.0;g=0.35;b=0.30;}
        const auto byte=[](double value){return static_cast<std::uint8_t>(std::clamp(value,0.0,1.0)*255.0+0.5);};
        image[static_cast<std::size_t>(y)*kSize+static_cast<std::size_t>(x)]=Pixel{byte(b),byte(g),byte(r),255};
    }
    return image;
}
void WriteBitmap(const std::string& path,const Image& background,const Image& glass){
    Image composed(kSize*kSize);
    for(std::size_t i=0;i<composed.size();++i){
        const auto& under=background[i];const auto& over=glass[i];
        const auto blend=[&](std::uint8_t premultiplied,std::uint8_t below){
            return static_cast<std::uint8_t>(std::min(255,premultiplied+(below*(255-over.alpha)+127)/255));
        };
        composed[i]=Pixel{blend(over.blue,under.blue),blend(over.green,under.green),blend(over.red,under.red),255};
    }
    BITMAPFILEHEADER file{};BITMAPINFOHEADER info{};
    info.biSize=sizeof(info);info.biWidth=static_cast<LONG>(kSize);info.biHeight=-static_cast<LONG>(kSize);
    info.biPlanes=1;info.biBitCount=32;info.biCompression=BI_RGB;
    file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(info);
    file.bfSize=file.bfOffBits+static_cast<DWORD>(composed.size()*sizeof(Pixel));
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(&file),sizeof(file));
    out.write(reinterpret_cast<const char*>(&info),sizeof(info));
    out.write(reinterpret_cast<const char*>(composed.data()),static_cast<std::streamsize>(composed.size()*sizeof(Pixel)));
    if(!out)throw std::runtime_error("write "+path);
}
Image ReadBitmap(const std::string& path){
    std::ifstream in(path,std::ios::binary);
    BITMAPFILEHEADER file{};BITMAPINFOHEADER info{};
    in.read(reinterpret_cast<char*>(&file),sizeof(file));
    in.read(reinterpret_cast<char*>(&info),sizeof(info));
    if(!in||file.bfType!=0x4d42||info.biBitCount!=32||info.biWidth!=static_cast<LONG>(kSize)||std::abs(info.biHeight)!=static_cast<LONG>(kSize))
        throw std::runtime_error("background must be a 704 x 704 32-bit BMP: "+path);
    Image image(kSize*kSize);
    in.seekg(file.bfOffBits);
    for(UINT row=0;row<kSize;++row){
        const UINT y=info.biHeight>0?kSize-1-row:row;
        in.read(reinterpret_cast<char*>(image.data()+y*kSize),kSize*sizeof(Pixel));
    }
    if(!in)throw std::runtime_error("read "+path);
    for(auto& pixel:image)pixel.alpha=255;
    return image;
}
// The reference's default shape (200 x 200, 50 % roundness) and a widget-sized pane.
void DumpOver(Renderer& renderer,const std::string& directory,const std::string& background){
    const auto scene=ReadBitmap(background);
    WriteBitmap(directory+"/studio-reference-default.bmp",scene,renderer.Render(scene,Parameters(2.0f,Lens{152,152,400,400,50.0f})));
    WriteBitmap(directory+"/studio-reference-widget.bmp",scene,renderer.Render(scene,Parameters(1.0f,Lens{182,232,340,240,0.0f})));
}
void Dump(Renderer& renderer,const std::string& directory){
    const char* wallpapers[]={"orange","teal","night"};
    for(int kind=0;kind<3;++kind){
        const auto scene=Wallpaper(kind);
        WriteBitmap(directory+"/frosted-"+wallpapers[kind]+".bmp",scene,renderer.Render(scene,FrostParameters(1.0f,Lens{152,232,400,240},.7f,.6f,.5f),true));
    }
    WriteBitmap(directory+"/frosted-colour.bmp",Scene(0),renderer.Render(Scene(0),FrostParameters(1.0f,Lens{152,232,400,240},.7f,.6f,.5f),true));
    WriteBitmap(directory+"/frosted-colour-before.bmp",Scene(0),renderer.Render(Scene(0),FrostParameters(1.0f,Lens{152,232,400,240},0,0,0,false),true));
    const char* names[]={"colour","light","dark"};
    for(int variant=0;variant<3;++variant)for(const float dpi:{1.0f,2.0f}){
        const auto scene=Scene(variant);
        WriteBitmap(directory+"/studio-"+names[variant]+(dpi>1.5f?"-200":"-100")+".bmp",scene,renderer.Render(scene,Parameters(dpi)));
    }
}
}

int main(int argc,char** argv){
    try{
        Renderer renderer;
        ShapeConstants();
        FlatBackground(renderer);
        RefractionAndDispersion(renderer);
        HighDpiShadow(renderer);
        SubtractiveShadow(renderer);
        DockOuterShadow(renderer);
        SquareDiagonals(renderer);
        Controls(renderer);
        OtherOutlines(renderer);
        FrostedTint(renderer);
        if(argc>=3&&std::string(argv[1])=="--dump"){
            Dump(renderer,argv[2]);
            if(argc>=4)DumpOver(renderer,argv[2],argv[3]);
        }
    }catch(const std::exception& error){
        std::cerr<<"ERROR: "<<error.what()<<'\n';return 2;
    }
    if(failures){std::cerr<<"FAIL: "<<failures<<" studio shader assertions\n";return 1;}
    std::cout<<"PASS: production liquid-glass-studio D3D11 shader body, shadow, glare, dark edge, refraction and dispersion\n";
}
