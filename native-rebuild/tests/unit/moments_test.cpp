// 时光: the frame geometry, the player with a real picture file, and the
// session with a real widget window.
#include "apps/shell/moments_session.h"
#include "platform/windows/moments/moments_player.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <objbase.h>
namespace {
using namespace lume::platform::windows;
void Expect(bool ok,const char* message){if(!ok){std::cerr<<"FAIL: "<<message<<'\n';std::exit(1);}}
bool Has(const std::wstring& text,const wchar_t* part){return text.find(part)!=std::wstring::npos;}
class Files:public lume::settings::IFileStore{
public:
    bool Read(const std::string& p,std::string& out)const override{auto i=values.find(p);if(i==values.end())return false;out=i->second;return true;}
    bool Exists(const std::string& p)const override{return values.count(p)!=0;}
    bool Write(const std::string& p,const std::string& text)override{values[p]=text;return true;}
    bool Rename(const std::string& a,const std::string& b)override{if(!values.count(a))return false;values[b]=values[a];values.erase(a);return true;}
    bool Remove(const std::string& p)override{values.erase(p);return true;}
    std::map<std::string,std::string> values;
};
lume::ui::PageCommand Plus(lume::ui::PageCommand first,int offset){return static_cast<lume::ui::PageCommand>(static_cast<int>(first)+offset);}
void Pump(unsigned ms){
    const auto end=GetTickCount64()+ms;
    while(GetTickCount64()<end){MSG message{};while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){TranslateMessage(&message);DispatchMessageW(&message);}
        MsgWaitForMultipleObjects(0,nullptr,FALSE,10,QS_ALLINPUT);}
}
// A 24-bit picture file of one colour, 64 x 32.
void WriteBmp(const std::filesystem::path& path,unsigned char red,unsigned char green,unsigned char blue){
    constexpr int width=64,height=32;
    BITMAPFILEHEADER file{};BITMAPINFOHEADER info{};
    info.biSize=sizeof(info);info.biWidth=width;info.biHeight=height;info.biPlanes=1;info.biBitCount=24;
    file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(info);file.bfSize=file.bfOffBits+width*height*3;
    std::ofstream out(path,std::ios::binary|std::ios::trunc);
    out.write(reinterpret_cast<const char*>(&file),sizeof(file));out.write(reinterpret_cast<const char*>(&info),sizeof(info));
    for(int i=0;i<width*height;++i){const char pixel[3]{static_cast<char>(blue),static_cast<char>(green),static_cast<char>(red)};out.write(pixel,3);}
}
void Geometry(){
    Expect(MomentsIsPhoto(L"C:\\a\\b.JPG")&&MomentsIsVideo(L"C:\\a\\clip.Mp4")&&!MomentsSupported(L"C:\\a\\notes.txt")&&
        !MomentsSupported(L"C:\\a.jpg\\noextension")&&MomentsSupported(L"x.heic"),"photos and videos are told by their extension");
    // Two pixels side by side: red on the left, blue on the right (bytes are blue, green, red, unused).
    const std::uint8_t pair[8]{0,0,255,0, 255,0,0,0};
    constexpr std::uint32_t red=0xffff0000u,blue=0xff0000ffu;
    auto out=MomentsCover(pair,2,1,8,0,2,1);
    Expect(out.width==2&&out.height==1&&out.pixels[0]==red&&out.pixels[1]==blue,"an upright frame is copied as it is");
    out=MomentsCover(pair,2,1,8,180,2,1);
    Expect(out.pixels[0]==blue&&out.pixels[1]==red,"half a turn swaps the ends");
    out=MomentsCover(pair,2,1,8,90,1,2);
    Expect(out.width==1&&out.height==2&&out.pixels[0]==red&&out.pixels[1]==blue,"a quarter turn clockwise puts the left end on top");
    out=MomentsCover(pair,2,1,8,270,1,2);
    Expect(out.pixels[0]==blue&&out.pixels[1]==red,"a quarter turn the other way puts it at the bottom");
    // Rows that run upwards: the pointer is to the top row, the stride negative.
    const std::uint8_t rows[8]{255,0,0,0, 0,0,255,0};  // In memory: blue, then red.
    out=MomentsCover(rows+4,1,2,-4,0,1,2);
    Expect(out.pixels[0]==red&&out.pixels[1]==blue,"a negative stride reads the rows upwards");
    // Covering: a wide frame in a square keeps its middle.
    const std::uint8_t wide[16]{0,0,255,0, 0,255,0,0, 0,255,0,0, 255,0,0,0};
    out=MomentsCover(wide,4,1,16,0,2,1);
    Expect(out.pixels[0]==0xff00ff00u&&out.pixels[1]==0xff00ff00u,"what does not fit is cut off at both sides alike");
    WidgetBitmap plain;plain.width=plain.height=40;plain.pixels.assign(1600,0xffffffffu);
    MomentsRoundCorners(plain,12);
    Expect(plain.pixels[0]==0&&plain.pixels[39]==0&&plain.pixels[39*40]==0&&plain.pixels[1599]==0&&
        plain.pixels[20*40+20]==0xffffffffu&&plain.pixels[20]==0xffffffffu,"the four corners are cut away, the rest is left");
}
}
int main(){
    using lume::ui::PageCommand;
    Geometry();
    Expect(lume::ui::ParsePageCommand(L"v1|moments|add")==PageCommand::MomentsAdd&&
        lume::ui::ParsePageCommand(L"v1|moments|remove|60")==PageCommand::MomentsRemoveLast&&
        lume::ui::ParsePageCommand(L"v1|moments|remove|61")==PageCommand::Invalid&&
        lume::ui::ParsePageCommand(L"v1|moments|interval|3")==PageCommand::MomentsIntervalFirst&&
        lume::ui::ParsePageCommand(L"v1|moments|style|2")==PageCommand::MomentsStyleLast&&
        lume::ui::ParsePageCommand(L"v1|moments|shuffle|true")==PageCommand::MomentsShuffleOn,"the page's commands");
    Expect(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)),"COM");
    const auto folder=std::filesystem::temp_directory_path()/L"lume-moments-test";
    std::error_code error;std::filesystem::remove_all(folder,error);std::filesystem::create_directories(folder);
    const auto first=folder/L"海边.bmp",second=folder/L"second.bmp";
    WriteBmp(first,255,0,0);WriteBmp(second,0,0,255);
    {
        // The player decodes a real file and cuts it to the asked size.
        const HANDLE ready=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        MomentsPlayer player([&]{SetEvent(ready);});
        player.Show(first.wstring(),80,40,10);
        std::shared_ptr<const WidgetBitmap> frame;
        for(int i=0;i<100&&!frame;++i){WaitForSingleObject(ready,50);frame=player.Frame();}
        Expect(frame&&frame->width==80&&frame->height==40&&frame->pixels[20*80+40]==0xffff0000u&&frame->pixels[0]==0&&!player.Failed(),
            "a photo comes out at the asked size, with its corners cut");
        player.Show(first.wstring(),40,40,0);
        frame.reset();
        for(int i=0;i<100&&!(frame&&frame->width==40);++i){WaitForSingleObject(ready,50);frame=player.Frame();}
        Expect(frame&&frame->width==40&&frame->pixels[0]==0xffff0000u,"and again at another size");
        player.Show((folder/L"missing.jpg").wstring(),40,40,0);
        for(int i=0;i<100&&!player.Failed();++i)WaitForSingleObject(ready,50);
        Expect(player.Failed()&&!player.Frame(),"a file that is not there is reported, with nothing to show");
        player.Stop();
        Expect(!player.Frame(),"a stopped player shows nothing");
        CloseHandle(ready);
    }
    const auto instance=GetModuleHandleW(nullptr);
    Files files;
    {
        // A placed 1.1.5 strip still has the original geometry after restore
        // and a subsequent material change.
        constexpr const char* path = "moments-1.1.5.json";
        const std::string previous = R"({"version":1,"enabled":false,"locked":true,"material":"frosted-glass","placed":true,"x":86,"y":102,"width":345,"height":172})";
        files.values[path] = previous;
        lume::shell::MomentsSession restored(instance,path,{},[]{},&files);
        const auto geometryKept = [](const lume::widget::Preferences& prefs) {
            return prefs.placed && prefs.x == 86 && prefs.y == 102 && prefs.width == 345 && prefs.height == 172;
        };
        Expect(restored.Restore() && restored.Snapshot().locked && restored.Snapshot().frosted &&
            geometryKept(restored.Snapshot()) && files.values[path] == previous,
            "restore preserves a 1.1.5 Moments strip's saved size, position and material");
        auto reply = restored.HandlePage(PageCommand::MomentsLiquidGlass,nullptr);
        lume::widget::Preferences saved;
        Expect(reply && Has(*reply,L"\"saved\":true") && !restored.Snapshot().frosted &&
            lume::widget::Decode(files.values[path],saved,{}) && geometryKept(saved) && !saved.frosted,
            "changing another setting does not write larger bounds back");
    }
    {
        lume::shell::MomentsSession session(instance,"moments.json",{},[]{},&files);
        Expect(session.Restore()&&!session.Running()&&session.Items().empty(),"a widget that is off opens no window and has no files");
        auto reply=session.HandlePage(PageCommand::MomentsEnable,nullptr);
        Expect(reply&&session.Running()&&Has(*reply,L"\"type\":\"moments-state\"")&&Has(*reply,L"\"items\":[]")&&
            Has(*reply,L"\"interval\":8")&&Has(*reply,L"\"style\":\"1\"")&&session.Snapshot().width==400,"turned on: an empty strip");
        reply=session.HandlePage(Plus(PageCommand::MomentsScaleFirst,100),nullptr);
        Expect(reply&&Has(*reply,L"\"saved\":true")&&session.Snapshot().width==600&&session.Snapshot().height==285,
            "the strip grows to 150 percent");
        reply=session.HandlePage(Plus(PageCommand::MomentsScaleFirst,50),nullptr);
        Expect(reply&&Has(*reply,L"\"saved\":true")&&session.Snapshot().width==400&&session.Snapshot().height==190,
            "100 percent restores the strip's default size");
        Expect(!session.Add({L"C:\\notes.txt",L""}),"what cannot be shown is not added");
        Expect(session.Add({first.wstring(),second.wstring(),first.wstring()})&&session.Items().size()==2,"two files are added, the repeat is not");
        Expect(!session.Add({second.wstring()}),"a file that is there already is not added again");
        Expect(Has(session.State(),L"{\"name\":\"海边.bmp\",\"video\":false},{\"name\":\"second.bmp\",\"video\":false}"),"the page is told the names, not the paths");
        // Several files take turns: a photo stays for the interval.
        reply=session.HandlePage(PageCommand::MomentsIntervalFirst,nullptr);
        Expect(reply&&Has(*reply,L"\"interval\":3")&&Has(*reply,L"\"saved\":true"),"the interval is set from the page");
        const auto shown=session.Current();
        session.TickForTest(2);
        Expect(session.Current()==shown,"before its time is up the photo stays");
        session.TickForTest(1);
        Expect(session.Current()!=shown,"then the next one is shown");
        reply=session.HandlePage(PageCommand::MomentsStyleLast,nullptr);
        Expect(reply&&Has(*reply,L"\"style\":\"2\"")&&session.Snapshot().width==190&&session.Snapshot().height==190,"the square style makes the window square");
        reply=session.HandlePage(Plus(PageCommand::MomentsScaleFirst,100),nullptr);
        Expect(reply&&Has(*reply,L"\"saved\":true")&&session.Snapshot().width==285&&session.Snapshot().height==285,
            "the square grows to 150 percent");
        reply=session.HandlePage(Plus(PageCommand::MomentsScaleFirst,50),nullptr);
        Expect(reply&&Has(*reply,L"\"saved\":true")&&session.Snapshot().width==190&&session.Snapshot().height==190,
            "100 percent restores the square's default size");
        Expect(session.HandlePage(PageCommand::MomentsShuffleOn,nullptr).has_value(),"shuffle is switched on");
        reply=session.HandlePage(PageCommand::MomentsRemoveFirst,nullptr);
        Expect(reply&&session.Items().size()==1&&session.Items()[0]==second.wstring(),"the first file is taken out");
        Expect(session.HandlePage(Plus(PageCommand::MomentsRemoveFirst,5),nullptr).has_value()&&session.Items().size()==1,"a row that is not there changes nothing");
        session.Shutdown();
    }
    {
        lume::shell::MomentsSession again(instance,"moments.json",{},[]{},&files);
        Expect(again.Restore()&&again.Running()&&again.Items().size()==1&&Has(again.State(),L"\"style\":\"2\"")&&
            Has(again.State(),L"\"shuffle\":true")&&Has(again.State(),L"\"interval\":3"),"the files and the settings survive a restart");
        auto reply=again.HandlePage(PageCommand::MomentsReset,nullptr);
        Expect(reply&&Has(*reply,L"\"interval\":8")&&Has(*reply,L"\"shuffle\":false")&&again.Items().size()==1,"restoring the defaults keeps the files");
        reply=again.HandlePage(PageCommand::MomentsClear,nullptr);
        Expect(reply&&again.Items().empty()&&Has(*reply,L"\"items\":[]"),"all files are taken out");
        again.Shutdown();
    }
    std::filesystem::remove_all(folder,error);
    CoUninitialize();
    std::cout<<"moments passed\n";
    return 0;
}
