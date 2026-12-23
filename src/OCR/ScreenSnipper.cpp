#include "pch.h"
#include "ScreenSnipper.h"
#include "WindowsOcrService.h"
#include "LocalizationManager.h"
#include <vector>
#include <algorithm>

#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")

namespace dTranslate::OCR
{
    static std::vector<uint8_t> CropHBitmapToBmp(HBITMAP hSrcBmp, int x, int y, int width, int height)
    {
        if (width <= 0 || height <= 0 || hSrcBmp == nullptr) return {};

        HDC hScreenDC = GetDC(nullptr);
        HDC hSrcDC = CreateCompatibleDC(hScreenDC);
        HDC hDstDC = CreateCompatibleDC(hScreenDC);

        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = height; // bottom-up DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* pBits = nullptr;
        HBITMAP hDstBmp = CreateDIBSection(hDstDC, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);

        HGDIOBJ hOldSrc = SelectObject(hSrcDC, hSrcBmp);
        HGDIOBJ hOldDst = SelectObject(hDstDC, hDstBmp);

        BOOL copied = BitBlt(hDstDC, 0, 0, width, height, hSrcDC, x, y, SRCCOPY);

        SelectObject(hSrcDC, hOldSrc);
        SelectObject(hDstDC, hOldDst);
        DeleteDC(hSrcDC);
        DeleteDC(hDstDC);
        ReleaseDC(nullptr, hScreenDC);

        if (!copied || !pBits)
        {
            if (hDstBmp) DeleteObject(hDstBmp);
            return {};
        }

        DWORD rowSize = width * 4;
        DWORD imageSize = rowSize * height;
        DWORD fileSize = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + imageSize;

        std::vector<uint8_t> buffer(fileSize);

        BITMAPFILEHEADER bfh = {};
        bfh.bfType = 0x4D42; // "BM"
        bfh.bfSize = fileSize;
        bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);

        BITMAPINFOHEADER bih = {};
        bih.biSize = sizeof(BITMAPINFOHEADER);
        bih.biWidth = width;
        bih.biHeight = height;
        bih.biPlanes = 1;
        bih.biBitCount = 32;
        bih.biCompression = BI_RGB;
        bih.biSizeImage = imageSize;

        memcpy(buffer.data(), &bfh, sizeof(bfh));
        memcpy(buffer.data() + sizeof(bfh), &bih, sizeof(bih));
        if (pBits)
        {
            memcpy(buffer.data() + bfh.bfOffBits, pBits, imageSize);
        }

        DeleteObject(hDstBmp);
        return buffer;
    }

    ScreenSnipper& ScreenSnipper::Instance()
    {
        static ScreenSnipper instance;
        return instance;
    }

    ScreenSnipper::~ScreenSnipper()
    {
        CloseOverlay();
    }

    void ScreenSnipper::StartSnipping(
        std::wstring const& langCode,
        winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher,
        std::function<void(OcrResult const& result, bool autoTranslate)> onResult)
    {
        if (m_hWnd != nullptr)
        {
            return; // Already open
        }

        m_langCode = langCode;
        m_dispatcher = dispatcher;
        m_onResult = onResult;

        // 1. Capture virtual screen
        m_vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        m_vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        m_vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        m_vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);

        HDC hScreenDC = GetDC(nullptr);
        HDC hMemDC = CreateCompatibleDC(hScreenDC);
        m_hScreenBmp = CreateCompatibleBitmap(hScreenDC, m_vw, m_vh);
        HGDIOBJ hOld = SelectObject(hMemDC, m_hScreenBmp);
        if (!m_hScreenBmp || !BitBlt(hMemDC, 0, 0, m_vw, m_vh, hScreenDC, m_vx, m_vy, SRCCOPY))
        {
            SelectObject(hMemDC, hOld);
            DeleteDC(hMemDC);
            ReleaseDC(nullptr, hScreenDC);
            CloseOverlay();
            OcrResult result;
            result.errorMessage = L"Screen capture failed.";
            if (onResult) onResult(result, false);
            return;
        }

        // Pre-create dimmed base bitmap once
        m_hDimmedBmp = CreateCompatibleBitmap(hScreenDC, m_vw, m_vh);
        HDC hDimmedDC = CreateCompatibleDC(hScreenDC);
        HGDIOBJ hOldDim = SelectObject(hDimmedDC, m_hDimmedBmp);
        BitBlt(hDimmedDC, 0, 0, m_vw, m_vh, hMemDC, 0, 0, SRCCOPY);

        // Darken m_hDimmedBmp with 1x1 black DIB
        HDC hBlackDC = CreateCompatibleDC(hScreenDC);
        BITMAPINFO bmi1 = {};
        bmi1.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi1.bmiHeader.biWidth = 1;
        bmi1.bmiHeader.biHeight = 1;
        bmi1.bmiHeader.biPlanes = 1;
        bmi1.bmiHeader.biBitCount = 32;
        bmi1.bmiHeader.biCompression = BI_RGB;
        void* pBlackBits = nullptr;
        HBITMAP hBlackBmp = CreateDIBSection(hBlackDC, &bmi1, DIB_RGB_COLORS, &pBlackBits, nullptr, 0);
        HGDIOBJ hOldBlack = SelectObject(hBlackDC, hBlackBmp);
        if (pBlackBits) *static_cast<uint32_t*>(pBlackBits) = 0x00000000;

        BLENDFUNCTION bf = {};
        bf.BlendOp = AC_SRC_OVER;
        bf.BlendFlags = 0;
        bf.SourceConstantAlpha = 140; // 55% darkness
        bf.AlphaFormat = 0;

        AlphaBlend(hDimmedDC, 0, 0, m_vw, m_vh, hBlackDC, 0, 0, 1, 1, bf);

        SelectObject(hBlackDC, hOldBlack);
        DeleteObject(hBlackBmp);
        DeleteDC(hBlackDC);

        SelectObject(hDimmedDC, hOldDim);
        DeleteDC(hDimmedDC);

        // Pre-create back buffer bitmap once
        m_hBackBmp = CreateCompatibleBitmap(hScreenDC, m_vw, m_vh);

        SelectObject(hMemDC, hOld);
        DeleteDC(hMemDC);
        ReleaseDC(nullptr, hScreenDC);

        // 2. Register overlay window class
        static bool classRegistered = false;
        if (!classRegistered)
        {
            WNDCLASSEXW wc = { sizeof(wc) };
            wc.lpfnWndProc = OverlayWndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"dTranslate_ScreenSnipperOverlay";
            wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
            wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
            RegisterClassExW(&wc);
            classRegistered = true;
        }

        // 3. Reset states
        m_isSelecting = false;
        m_selectionDone = false;
        m_keyboardBtn = 0;
        m_selectedRect = { 0, 0, 0, 0 };
        m_hoveredBtn = 0;

        // 4. Create fullscreen overlay
        m_hWnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            L"dTranslate_ScreenSnipperOverlay",
            L"dTranslate Screen Snipper",
            WS_POPUP | WS_VISIBLE,
            m_vx, m_vy, m_vw, m_vh,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);

        if (m_hWnd)
        {
            SetForegroundWindow(m_hWnd);
            SetFocus(m_hWnd);
        }
        else
        {
            CloseOverlay();
            OcrResult result;
            result.errorMessage = L"Unable to open screen capture.";
            if (onResult) onResult(result, false);
        }
    }

    void ScreenSnipper::CloseOverlay()
    {
        if (m_hWnd != nullptr)
        {
            HWND h = m_hWnd;
            m_hWnd = nullptr;
            DestroyWindow(h);
        }
        if (m_hScreenBmp != nullptr)
        {
            DeleteObject(m_hScreenBmp);
            m_hScreenBmp = nullptr;
        }
        if (m_hDimmedBmp != nullptr)
        {
            DeleteObject(m_hDimmedBmp);
            m_hDimmedBmp = nullptr;
        }
        if (m_hBackBmp != nullptr)
        {
            DeleteObject(m_hBackBmp);
            m_hBackBmp = nullptr;
        }
        m_isSelecting = false;
        m_selectionDone = false;
        m_keyboardBtn = 0;
        m_hoveredBtn = 0;
    }

    LRESULT CALLBACK ScreenSnipper::OverlayWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
    {
        ScreenSnipper& snipper = ScreenSnipper::Instance();

        switch (uMsg)
        {
        case WM_PAINT:
            snipper.OnPaint(hWnd);
            return 0;

        case WM_ERASEBKGND:
            return 1; // Prevent flicker

        case WM_LBUTTONDOWN:
            snipper.OnLButtonDown(hWnd, (short)LOWORD(lParam), (short)HIWORD(lParam));
            return 0;

        case WM_MOUSEMOVE:
            snipper.OnMouseMove(hWnd, (short)LOWORD(lParam), (short)HIWORD(lParam));
            return 0;

        case WM_LBUTTONUP:
            snipper.OnLButtonUp(hWnd, (short)LOWORD(lParam), (short)HIWORD(lParam));
            return 0;

        case WM_KEYDOWN:
            snipper.OnKeyDown(hWnd, wParam);
            return 0;

        case WM_RBUTTONDOWN:
            snipper.CloseOverlay();
            return 0;

        case WM_DESTROY:
            snipper.m_hWnd = nullptr;
            return 0;
        }

        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }

    void ScreenSnipper::OnPaint(HWND hWnd)
    {
        PAINTSTRUCT ps;
        HDC hDC = BeginPaint(hWnd, &ps);

        if (!m_hDimmedBmp || !m_hScreenBmp || !m_hBackBmp)
        {
            EndPaint(hWnd, &ps);
            return;
        }

        HDC hMemDC = CreateCompatibleDC(hDC);
        HGDIOBJ hOldBack = SelectObject(hMemDC, m_hBackBmp);

        HDC hDimDC = CreateCompatibleDC(hDC);
        HGDIOBJ hOldDim = SelectObject(hDimDC, m_hDimmedBmp);

        HDC hSrcDC = CreateCompatibleDC(hDC);
        HGDIOBJ hOldSrc = SelectObject(hSrcDC, m_hScreenBmp);

        // 1. Draw pre-dimmed base screenshot
        BitBlt(hMemDC, 0, 0, m_vw, m_vh, hDimDC, 0, 0, SRCCOPY);

        // 2. If dragging or selection is done, restore bright region
        RECT sel = m_selectedRect;
        int selW = sel.right - sel.left;
        int selH = sel.bottom - sel.top;
        if (selW > 0 && selH > 0)
        {
            BitBlt(hMemDC, sel.left, sel.top, selW, selH, hSrcDC, sel.left, sel.top, SRCCOPY);

            HPEN hPen = CreatePen(PS_SOLID, 2, RGB(37, 99, 235));
            HGDIOBJ hOldPen = SelectObject(hMemDC, hPen);
            HGDIOBJ hOldBrush = SelectObject(hMemDC, GetStockObject(NULL_BRUSH));
            Rectangle(hMemDC, sel.left - 1, sel.top - 1, sel.right + 1, sel.bottom + 1);
            SelectObject(hMemDC, hOldPen);
            SelectObject(hMemDC, hOldBrush);
            DeleteObject(hPen);
        }

        // 3. Top instruction pill before selection begins
        if (!m_selectionDone && !m_isSelecting)
        {
            UINT dpi = GetDpiForWindow(hWnd);
            if (dpi == 0) dpi = GetDpiForSystem();
            float scale = (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
            if (scale < 1.0f) scale = 1.0f;

            auto const& loc = dTranslate::Storage::LocalizationManager::Instance();
            std::wstring bannerText = loc.Get(L"OcrInstruction");
            bannerText += loc.GetCurrentLanguage() == L"ru" ? L"  ·  Пробел: выбор с клавиатуры" : L"  ·  Space: keyboard selection";

            int bannerH = static_cast<int>(36 * scale);
            int fontH = static_cast<int>(14 * scale);
            int bannerW = static_cast<int>(600 * scale);
            int bannerX = (m_vw - bannerW) / 2;
            int bannerY = static_cast<int>(40 * scale);
            int cornerR = static_cast<int>(8 * scale);

            RECT bRect = { bannerX, bannerY, bannerX + bannerW, bannerY + bannerH };
            HBRUSH hBg = CreateSolidBrush(RGB(24, 24, 27));
            HPEN hPen = CreatePen(PS_SOLID, 1, RGB(63, 63, 70));
            HGDIOBJ oB = SelectObject(hMemDC, hBg);
            HGDIOBJ oP = SelectObject(hMemDC, hPen);
            RoundRect(hMemDC, bRect.left, bRect.top, bRect.right, bRect.bottom, cornerR, cornerR);
            SelectObject(hMemDC, oB);
            SelectObject(hMemDC, oP);
            DeleteObject(hBg);
            DeleteObject(hPen);

            HFONT hFont = CreateFontW(-fontH, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            HGDIOBJ oFont = SelectObject(hMemDC, hFont);
            SetBkMode(hMemDC, TRANSPARENT);
            SetTextColor(hMemDC, RGB(228, 228, 231));
            DrawTextW(hMemDC, bannerText.c_str(), -1, &bRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hMemDC, oFont);
            DeleteObject(hFont);
        }

        // 4. If selection is done, draw floating toolbar
        if (m_selectionDone && selW > 10 && selH > 10)
        {
            UINT dpi = GetDpiForWindow(hWnd);
            if (dpi == 0) dpi = GetDpiForSystem();
            float scale = (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
            if (scale < 1.0f) scale = 1.0f;

            auto const& loc = dTranslate::Storage::LocalizationManager::Instance();
            std::wstring transText = loc.Get(L"OcrBtnTranslate");
            std::wstring copyText = loc.Get(L"OcrBtnCopy");
            std::wstring cancelText = loc.Get(L"OcrBtnCancel");

            int btnGap = static_cast<int>(8 * scale);
            int padding = static_cast<int>(8 * scale);
            int tbH = static_cast<int>(48 * scale);
            int margin = static_cast<int>(10 * scale);
            int btnH = static_cast<int>(34 * scale);
            int fontH = static_cast<int>(14 * scale);
            int cornerR = static_cast<int>(8 * scale);

            HFONT hFont = CreateFontW(-fontH, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            HGDIOBJ hOldFont = SelectObject(hMemDC, hFont);

            auto CalcBtnWidth = [&](std::wstring const& text) -> int
            {
                RECT rc = { 0, 0, 0, 0 };
                DrawTextW(hMemDC, text.c_str(), -1, &rc, DT_CALCRECT | DT_SINGLELINE);
                int textW = rc.right - rc.left;
                int minW = static_cast<int>(85 * scale);
                int pad = static_cast<int>(24 * scale);
                return (std::max)(minW, textW + pad);
            };

            int btnW1 = CalcBtnWidth(transText);
            int btnW2 = CalcBtnWidth(copyText);
            int btnW3 = CalcBtnWidth(cancelText);

            int tbW = padding * 2 + btnW1 + btnW2 + btnW3 + btnGap * 2;

            int tbX = sel.left + (selW - tbW) / 2;
            if (tbX < margin) tbX = margin;
            if (tbX + tbW > m_vw - margin) tbX = m_vw - tbW - margin;

            int tbY = sel.bottom + margin;
            if (tbY + tbH > m_vh - margin) tbY = sel.top - tbH - margin;
            if (tbY < margin) tbY = margin;

            RECT tbRect = { tbX, tbY, tbX + tbW, tbY + tbH };
            HBRUSH hTbBg = CreateSolidBrush(RGB(30, 30, 30));
            HPEN hTbBorder = CreatePen(PS_SOLID, 1, RGB(70, 70, 75));
            HGDIOBJ hOldB = SelectObject(hMemDC, hTbBg);
            HGDIOBJ hOldP = SelectObject(hMemDC, hTbBorder);
            RoundRect(hMemDC, tbRect.left, tbRect.top, tbRect.right, tbRect.bottom, cornerR + 2, cornerR + 2);
            SelectObject(hMemDC, hOldB);
            SelectObject(hMemDC, hOldP);
            DeleteObject(hTbBg);
            DeleteObject(hTbBorder);

            int b1Left = tbX + padding;
            int b2Left = b1Left + btnW1 + btnGap;
            int b3Left = b2Left + btnW2 + btnGap;
            int btnTop = tbY + (tbH - btnH) / 2;

            m_btnTranslateRect = { b1Left, btnTop, b1Left + btnW1, btnTop + btnH };
            m_btnCopyRect = { b2Left, btnTop, b2Left + btnW2, btnTop + btnH };
            m_btnCancelRect = { b3Left, btnTop, b3Left + btnW3, btnTop + btnH };

            SetBkMode(hMemDC, TRANSPARENT);

            auto DrawBtn = [&](RECT const& rc, wchar_t const* text, COLORREF bgCol, COLORREF textCol)
            {
                HBRUSH hBtnBg = CreateSolidBrush(bgCol);
                HPEN hBtnPen = CreatePen(PS_SOLID, 1, bgCol);
                HGDIOBJ oB = SelectObject(hMemDC, hBtnBg);
                HGDIOBJ oP = SelectObject(hMemDC, hBtnPen);
                RoundRect(hMemDC, rc.left, rc.top, rc.right, rc.bottom, cornerR, cornerR);
                SelectObject(hMemDC, oB);
                SelectObject(hMemDC, oP);
                DeleteObject(hBtnBg);
                DeleteObject(hBtnPen);

                SetTextColor(hMemDC, textCol);
                RECT textRc = rc;
                DrawTextW(hMemDC, text, -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            };

            COLORREF btn1Bg = (m_hoveredBtn == 1) ? RGB(29, 78, 216) : RGB(37, 99, 235);
            DrawBtn(m_btnTranslateRect, transText.c_str(), btn1Bg, RGB(255, 255, 255));

            COLORREF btn2Bg = (m_hoveredBtn == 2) ? RGB(63, 63, 70) : RGB(45, 45, 48);
            DrawBtn(m_btnCopyRect, copyText.c_str(), btn2Bg, RGB(255, 255, 255));

            COLORREF btn3Bg = (m_hoveredBtn == 3) ? RGB(185, 28, 28) : RGB(45, 45, 48);
            DrawBtn(m_btnCancelRect, cancelText.c_str(), btn3Bg, RGB(220, 220, 220));
            if (m_keyboardBtn)
            {
                RECT focus = m_keyboardBtn == 1 ? m_btnTranslateRect : m_keyboardBtn == 2 ? m_btnCopyRect : m_btnCancelRect;
                InflateRect(&focus, -2, -2);
                DrawFocusRect(hMemDC, &focus);
            }

            SelectObject(hMemDC, hOldFont);
            DeleteObject(hFont);
        }

        // 5. Transfer to screen
        BitBlt(hDC, 0, 0, m_vw, m_vh, hMemDC, 0, 0, SRCCOPY);

        SelectObject(hSrcDC, hOldSrc);
        DeleteDC(hSrcDC);

        SelectObject(hDimDC, hOldDim);
        DeleteDC(hDimDC);

        SelectObject(hMemDC, hOldBack);
        DeleteDC(hMemDC);

        EndPaint(hWnd, &ps);
    }

    void ScreenSnipper::OnLButtonDown(HWND hWnd, int x, int y)
    {
        POINT pt = { x, y };

        if (m_selectionDone)
        {
            if (PtInRect(&m_btnTranslateRect, pt))
            {
                ExecuteAction(true);
                return;
            }
            if (PtInRect(&m_btnCopyRect, pt))
            {
                ExecuteAction(false);
                return;
            }
            if (PtInRect(&m_btnCancelRect, pt))
            {
                CloseOverlay();
                return;
            }

            // Clicked outside toolbar, restart selection
            m_selectionDone = false;
        }

        m_isSelecting = true;
        m_ptStart = pt;
        m_ptCurrent = pt;
        m_selectedRect = { pt.x, pt.y, pt.x, pt.y };
        SetCapture(hWnd);
        InvalidateRect(hWnd, nullptr, FALSE);
    }

    void ScreenSnipper::OnMouseMove(HWND hWnd, int x, int y)
    {
        POINT pt = { x, y };

        if (m_selectionDone)
        {
            int oldHover = m_hoveredBtn;
            if (PtInRect(&m_btnTranslateRect, pt))
            {
                m_hoveredBtn = 1;
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
            }
            else if (PtInRect(&m_btnCopyRect, pt))
            {
                m_hoveredBtn = 2;
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
            }
            else if (PtInRect(&m_btnCancelRect, pt))
            {
                m_hoveredBtn = 3;
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
            }
            else
            {
                m_hoveredBtn = 0;
                SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            }

            if (m_hoveredBtn != oldHover)
            {
                InvalidateRect(hWnd, nullptr, FALSE);
            }
            return;
        }

        if (m_isSelecting)
        {
            m_ptCurrent = pt;
            int left = (std::min)(m_ptStart.x, m_ptCurrent.x);
            int top = (std::min)(m_ptStart.y, m_ptCurrent.y);
            int right = (std::max)(m_ptStart.x, m_ptCurrent.x);
            int bottom = (std::max)(m_ptStart.y, m_ptCurrent.y);
            m_selectedRect = { left, top, right, bottom };
            InvalidateRect(hWnd, nullptr, FALSE);
        }
    }

    void ScreenSnipper::OnLButtonUp(HWND hWnd, int x, int y)
    {
        if (m_isSelecting)
        {
            m_isSelecting = false;
            ReleaseCapture();

            m_ptCurrent = { x, y };
            int left = (std::min)(m_ptStart.x, m_ptCurrent.x);
            int top = (std::min)(m_ptStart.y, m_ptCurrent.y);
            int right = (std::max)(m_ptStart.x, m_ptCurrent.x);
            int bottom = (std::max)(m_ptStart.y, m_ptCurrent.y);

            if ((right - left > 10) && (bottom - top > 10))
            {
                m_selectedRect = { left, top, right, bottom };
                m_selectionDone = true;
            }
            else
            {
                m_selectedRect = { 0, 0, 0, 0 };
                m_selectionDone = false;
            }
            InvalidateRect(hWnd, nullptr, FALSE);
        }
    }

    void ScreenSnipper::OnKeyDown(HWND hWnd, WPARAM wParam)
    {
        if (wParam == VK_ESCAPE) { CloseOverlay(); return; }
        if (!m_selectionDone && wParam == VK_SPACE)
        {
            LONG width = (std::min)(m_vw, 240);
            LONG height = (std::min)(m_vh, 120);
            m_selectedRect = { (m_vw - width) / 2, (m_vh - height) / 2,
                (m_vw + width) / 2, (m_vh + height) / 2 };
            m_selectionDone = true;
            m_keyboardBtn = 1;
        }
        else if (m_selectionDone && wParam == VK_TAB)
        {
            m_keyboardBtn = (::GetKeyState(VK_SHIFT) & 0x8000)
                ? (m_keyboardBtn <= 1 ? 3 : m_keyboardBtn - 1)
                : (m_keyboardBtn % 3 + 1);
        }
        else if (m_selectionDone && wParam == VK_RETURN)
        {
            if (m_keyboardBtn == 3) CloseOverlay();
            else ExecuteAction(m_keyboardBtn != 2);
            return;
        }
        else if (m_selectionDone && wParam == 'C' && (::GetKeyState(VK_CONTROL) & 0x8000))
        {
            ExecuteAction(false);
            return;
        }
        else if (m_selectionDone && wParam >= VK_LEFT && wParam <= VK_DOWN)
        {
            LONG dx = wParam == VK_LEFT ? -10 : wParam == VK_RIGHT ? 10 : 0;
            LONG dy = wParam == VK_UP ? -10 : wParam == VK_DOWN ? 10 : 0;
            auto& r = m_selectedRect;
            if (::GetKeyState(VK_SHIFT) & 0x8000)
            {
                r.right = (std::max)(r.left + 11, (std::min)(static_cast<LONG>(m_vw), r.right + dx));
                r.bottom = (std::max)(r.top + 11, (std::min)(static_cast<LONG>(m_vh), r.bottom + dy));
            }
            else
            {
                dx = (std::max)(-r.left, (std::min)(static_cast<LONG>(m_vw) - r.right, dx));
                dy = (std::max)(-r.top, (std::min)(static_cast<LONG>(m_vh) - r.bottom, dy));
                OffsetRect(&r, dx, dy);
            }
        }
        InvalidateRect(hWnd, nullptr, FALSE);
    }

    void ScreenSnipper::ExecuteAction(bool autoTranslate)
    {
        int cropX = m_selectedRect.left;
        int cropY = m_selectedRect.top;
        int cropW = m_selectedRect.right - m_selectedRect.left;
        int cropH = m_selectedRect.bottom - m_selectedRect.top;

        auto bmpBytes = CropHBitmapToBmp(m_hScreenBmp, cropX, cropY, cropW, cropH);

        auto dispatcher = m_dispatcher;
        auto onResult = m_onResult;

        CloseOverlay();

        if (!bmpBytes.empty())
        {
            WindowsOcrService::Instance().RecognizeBmpBufferAsync(
                bmpBytes,
                m_langCode,
                dispatcher,
                [onResult, autoTranslate](OcrResult const& res)
                {
                    if (onResult) onResult(res, autoTranslate);
                });
        }
        else if (onResult)
        {
            OcrResult result;
            result.errorMessage = L"Screen capture failed.";
            onResult(result, autoTranslate);
        }
    }
}
