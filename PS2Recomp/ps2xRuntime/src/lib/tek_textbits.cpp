#include "runtime/tek_textbits.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace tek_textbits
{
    bool draw(const std::string &text, int pixelHeight, std::vector<uint8_t> &bits, int &w, int &h)
    {
        bits.clear();
        w = h = 0;
#if defined(_WIN32)
        if (text.empty())
            return false;
        HDC dc = CreateCompatibleDC(nullptr);
        if (!dc)
            return false;
        HFONT font = CreateFontW(-pixelHeight, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial");
        HGDIOBJ oldFont = SelectObject(dc, font);
        const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
        std::wstring wide(n > 0 ? n - 1 : 0, L'\0');
        if (n > 1)
            MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), n);
        SIZE size{};
        GetTextExtentPoint32W(dc, wide.c_str(), static_cast<int>(wide.size()), &size);
        w = size.cx;
        h = size.cy;
        bool ok = false;
        if (w > 0 && h > 0 && w < 4096 && h < 512)
        {
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h; // top-down
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            void *px = nullptr;
            HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &px, nullptr, 0);
            if (bmp && px)
            {
                HGDIOBJ oldBmp = SelectObject(dc, bmp);
                RECT r{0, 0, w, h};
                FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(255, 255, 255));
                TextOutW(dc, 0, 0, wide.c_str(), static_cast<int>(wide.size()));
                GdiFlush();
                bits.resize(static_cast<size_t>(w) * h);
                const uint32_t *p = static_cast<const uint32_t *>(px);
                for (size_t i = 0; i < bits.size(); ++i)
                    bits[i] = (p[i] & 0x00FFFFFFu) ? 1 : 0;
                SelectObject(dc, oldBmp);
                ok = true;
            }
            if (bmp)
                DeleteObject(bmp);
        }
        SelectObject(dc, oldFont);
        DeleteObject(font);
        DeleteDC(dc);
        return ok;
#else
        (void)text;
        (void)pixelHeight;
        return false;
#endif
    }
}
