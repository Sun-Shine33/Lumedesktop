// Renders every time-widget style onto a wallpaper-like gradient and writes one PNG.
// A developer aid for checking the card clocks and material panels by eye; not a test.
#include "platform/windows/clock/clock_renderer.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <vector>

using namespace lume;
using namespace lume::platform::windows;
using Microsoft::WRL::ComPtr;

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    const unsigned dpi = argc > 2 ? static_cast<unsigned>(_wtoi(argv[2])) : 144;
    const int scale = argc > 3 ? _wtoi(argv[3]) : 100;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 3;
    ClockRenderer renderer;
    if (!renderer.Initialize()) return 4;
    // A Wednesday: the longest weekday name is the tightest fit.
    const SYSTEMTIME time{2026, 12, 3, 2, 10, 9, 36, 0};
    struct Cell { ClockBitmap bitmap; };
    std::vector<Cell> cells;
    const std::size_t first = argc > 4 ? static_cast<std::size_t>(_wtoi(argv[4])) : 0;
    for (std::size_t index = first; index < clock::kStyleCount; ++index) {
        const auto style = static_cast<clock::Style>(index);
        if (clock::Retired(style)) continue;
        for (int material : {clock::kMaterialNone, clock::kMaterialFrosted}) {
            if (!clock::ValidMaterial(style, material)) continue;
            clock::Appearance appearance = clock::DefaultProfiles()[index];
            appearance.material = material;
            appearance.scale = scale;
            Cell cell;
            if (!renderer.Render(style, appearance, time, dpi, cell.bitmap)) return 5;
            cells.push_back(std::move(cell));
        }
    }
    const unsigned gap = 36, sheetWidth = argc > 5 ? static_cast<unsigned>(_wtoi(argv[5])) : 2400;
    unsigned x = gap, y = gap, rowHeight = 0;
    std::vector<POINT> places;
    for (const auto& cell : cells) {
        if (x + cell.bitmap.width + gap > sheetWidth && x > gap) { x = gap; y += rowHeight + gap; rowHeight = 0; }
        places.push_back({static_cast<LONG>(x), static_cast<LONG>(y)});
        x += cell.bitmap.width + gap;
        rowHeight = std::max(rowHeight, cell.bitmap.height);
    }
    const unsigned sheetHeight = y + rowHeight + gap;
    std::vector<std::uint32_t> sheet(static_cast<std::size_t>(sheetWidth) * sheetHeight);
    for (unsigned row = 0; row < sheetHeight; ++row) for (unsigned column = 0; column < sheetWidth; ++column) {
        const float u = static_cast<float>(column) / sheetWidth, v = static_cast<float>(row) / sheetHeight;
        const auto r = static_cast<std::uint32_t>(40 + 150 * u), g = static_cast<std::uint32_t>(96 + 60 * v),
            b = static_cast<std::uint32_t>(190 - 90 * u * v);
        sheet[static_cast<std::size_t>(row) * sheetWidth + column] = 0xff000000u | (r << 16) | (g << 8) | b;
    }
    for (std::size_t index = 0; index < cells.size(); ++index) {
        const auto& bitmap = cells[index].bitmap;
        for (unsigned row = 0; row < bitmap.height; ++row) for (unsigned column = 0; column < bitmap.width; ++column) {
            const std::uint32_t source = bitmap.pixels[static_cast<std::size_t>(row) * bitmap.width + column];
            auto& target = sheet[static_cast<std::size_t>(places[index].y + row) * sheetWidth + places[index].x + column];
            const std::uint32_t inverse = 255 - (source >> 24);
            std::uint32_t result = 0xff000000u;
            for (int shift = 0; shift < 24; shift += 8)
                result |= std::min(255u, ((source >> shift) & 255) + ((target >> shift) & 255) * inverse / 255) << shift;
            target = result;
        }
    }
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(argv[1], GENERIC_WRITE)) ||
        FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize(sheetWidth, sheetHeight)) || FAILED(frame->SetPixelFormat(&format)) ||
        FAILED(frame->WritePixels(sheetHeight, sheetWidth * 4, static_cast<UINT>(sheet.size() * 4),
            reinterpret_cast<BYTE*>(sheet.data()))) || FAILED(frame->Commit()) || FAILED(encoder->Commit())) return 6;
    std::printf("%ux%u cells=%zu\n", sheetWidth, sheetHeight, cells.size());
    return 0;
}
