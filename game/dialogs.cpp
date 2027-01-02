/* The questions a PS3 asks outside the game: a message with buttons, and a list of saves (docs/dialogs.md).
 *
 * The game calls the system software for them; libs/system/host_ui.h hands them to us. This is a small window of its own over
 * the game's picture. It never takes the focus: the game's window gets its messages from the thread that draws, and a window
 * that waits for that thread could stop the game. So keys and controllers are read, not received.
 *
 * NCAA_DIALOGS=0 is the old way: our code answers by itself. NCAA_DIALOG_TEST=1 asks one of each kind at the start. */
#include <windows.h>
#include <windowsx.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../external/ps3recomp/libs/input/cellPad.h"
#include "../external/ps3recomp/libs/system/host_ui.h"

namespace {

constexpr int kNoticeMs = 4000;     /* how long a message without a question stays */
constexpr int kRows = 6;            /* rows of a list that are visible at once */

struct Row { std::wstring title, detail, when; };
struct Question {
    int kind = 0, pick = 0, can_leave = 0, first = 0;
    std::wstring text;
    std::vector<Row> rows;
    ps3_ui_done done = nullptr;
    void* arg = nullptr;
    HANDLE answered = nullptr;      /* for a caller that waits */
    int answer = PS3_UI_CLOSED;
};

std::mutex        g_one;            /* one question at a time */
std::atomic<bool> g_close{false};
int               g_mouse = -1;     /* a button or row that was clicked */
std::vector<RECT> g_hit;            /* where they are */

std::wstring wide(const char* s)
{
    if (!s) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, 0);
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}

HWND game_window()
{
    HWND found = nullptr;
    EnumWindows([](HWND h, LPARAM p) -> BOOL {
        DWORD pid = 0; char name[32] = "";
        GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId() || !GetClassNameA(h, name, sizeof name) || strcmp(name, "ps3recomp_d3d12")) return TRUE;
        *(HWND*)p = h;
        return FALSE;
    }, (LPARAM)&found);
    return found;
}

/* The part of the screen that the picture covers. */
RECT picture(HWND game)
{
    RECT r{};
    if (game && !IsIconic(game) && GetClientRect(game, &r) && r.right > 320 && r.bottom > 180) {
        MapWindowPoints(game, nullptr, (POINT*)&r, 2);
        return r;
    }
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
    return r;
}

struct Look {
    int u;                          /* one unit: a 720th of the picture's height */
    HFONT text, small_, bold;
    explicit Look(int height)
    {
        u = height < 540 ? 100 * 540 / 720 : 100 * height / 720;
        auto font = [&](int px, int weight) {
            return CreateFontW(-at(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        };
        text = font(21, FW_NORMAL); bold = font(21, FW_SEMIBOLD); small_ = font(15, FW_NORMAL);
    }
    ~Look() { DeleteObject(text); DeleteObject(bold); DeleteObject(small_); }
    int at(int px) const { return px * u / 100; }
};

void box(HDC dc, const RECT& r, COLORREF c)
{
    HBRUSH b = CreateSolidBrush(c); FillRect(dc, &r, b); DeleteObject(b);
}

/* Draws the question, or with dc == nullptr only says how large it is. */
SIZE draw(HDC dc, const Question& q, const Look& k, int width)
{
    const bool measure = !dc;
    HDC own = measure ? CreateCompatibleDC(nullptr) : nullptr, d = measure ? own : dc;
    const int pad = k.at(28), inner = width - 2 * pad;
    int y = pad;
    SetBkMode(d, TRANSPARENT);
    HGDIOBJ old = SelectObject(d, k.text);
    RECT r{pad, y, pad + inner, y};
    const UINT how = DT_WORDBREAK | DT_NOPREFIX | (q.kind == PS3_UI_LIST ? DT_LEFT : DT_CENTER);
    DrawTextW(d, q.text.c_str(), -1, &r, how | DT_CALCRECT);
    const int text_h = r.bottom - r.top;
    if (!measure) {
        RECT all{0, 0, width, 10000}; box(d, all, RGB(18, 22, 30));
        RECT line{0, 0, width, k.at(4)}; box(d, line, RGB(232, 119, 34));
        r = {pad, y, pad + inner, y + text_h}; SetTextColor(d, RGB(240, 243, 248));
        DrawTextW(d, q.text.c_str(), -1, &r, how);
        g_hit.clear();
    }
    y += text_h + k.at(20);
    if (q.kind == PS3_UI_LIST) {
        const int h = k.at(54), n = (int)q.rows.size(), shown = n < kRows ? n : kRows;
        for (int i = 0; i < shown; i++, y += h + k.at(4)) {
            if (measure) continue;
            const int at = q.first + i; const Row& row = q.rows[at]; const bool on = at == q.pick;
            RECT b{pad, y, pad + inner, y + h};
            box(d, b, on ? RGB(232, 119, 34) : RGB(33, 39, 51));
            while ((int)g_hit.size() < at) g_hit.push_back(RECT{});
            g_hit.push_back(b);
            RECT t{b.left + k.at(14), b.top + k.at(5), b.right - k.at(14), b.top + k.at(31)};
            SetTextColor(d, on ? RGB(16, 18, 22) : RGB(240, 243, 248));
            SelectObject(d, k.small_);
            RECT w = t; DrawTextW(d, row.when.c_str(), -1, &w, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER);
            RECT m = t; DrawTextW(d, row.when.c_str(), -1, &m, DT_SINGLELINE | DT_NOPREFIX | DT_CALCRECT);
            SelectObject(d, k.bold);
            t.right -= (m.right - m.left) + k.at(12);
            DrawTextW(d, row.title.c_str(), -1, &t, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | DT_VCENTER | DT_NOCLIP);
            SelectObject(d, k.small_);
            SetTextColor(d, on ? RGB(40, 30, 20) : RGB(160, 170, 185));
            RECT e{b.left + k.at(14), b.top + k.at(30), b.right - k.at(14), b.bottom - k.at(3)};
            DrawTextW(d, row.detail.c_str(), -1, &e, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | DT_VCENTER | DT_NOCLIP);
        }
        y += k.at(10);
    } else if (q.kind != PS3_UI_NOTICE) {
        static const wchar_t* const words[] = {L"Yes", L"No"};
        const int n = q.kind == PS3_UI_OK ? 1 : 2, bw = k.at(150), bh = k.at(40), gap = k.at(16);
        int x = (width - n * bw - (n - 1) * gap) / 2;
        for (int i = 0; i < n && !measure; i++, x += bw + gap) {
            RECT b{x, y, x + bw, y + bh}; const bool on = i == q.pick;
            box(d, b, on ? RGB(232, 119, 34) : RGB(33, 39, 51)); g_hit.push_back(b);
            SelectObject(d, k.bold); SetTextColor(d, on ? RGB(16, 18, 22) : RGB(240, 243, 248));
            DrawTextW(d, n == 1 ? L"OK" : words[i], -1, &b, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        y += bh + k.at(16);
    }
    if (q.kind != PS3_UI_NOTICE) {
        std::wstring hint = L"Cross (A) or Enter: choose";
        if (q.can_leave) hint += L"      Circle (B) or Esc: back";
        if (q.kind == PS3_UI_LIST && (int)q.rows.size() > kRows)
            hint += L"      " + std::to_wstring(q.pick + 1) + L" of " + std::to_wstring(q.rows.size());
        RECT h{pad, y, pad + inner, y + k.at(20)};
        if (!measure) {
            SelectObject(d, k.small_); SetTextColor(d, RGB(160, 170, 185));
            DrawTextW(d, hint.c_str(), -1, &h, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        y += k.at(20);
    }
    y += pad - k.at(8);
    SelectObject(d, old);
    if (own) DeleteDC(own);
    return {width, y};
}

const Question* g_shown; const Look* g_look; int g_width;
LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN: {
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        for (size_t i = 0; i < g_hit.size(); i++) if (PtInRect(&g_hit[i], p)) g_mouse = (int)i;
        return 0; }
    case WM_PRINTCLIENT:
    case WM_PAINT: {
        PAINTSTRUCT ps{}; HDC dc = msg == WM_PAINT ? BeginPaint(h, &ps) : (HDC)wp;
        RECT r; GetClientRect(h, &r);
        HDC mem = CreateCompatibleDC(dc); HBITMAP bmp = CreateCompatibleBitmap(dc, r.right, r.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        if (g_shown) draw(mem, *g_shown, *g_look, g_width);
        BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem);
        if (msg == WM_PAINT) EndPaint(h, &ps);
        return 0; }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

enum { UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8, YES = 16, BACK = 32 };
/* What is held right now, on every controller and, while the game is in front, on the keyboard. */
unsigned held(HWND game)
{
    const unsigned b = cellPad_host_buttons();
    unsigned k = 0;
    if (b & CELL_PAD_CTRL_UP) k |= UP;
    if (b & CELL_PAD_CTRL_DOWN) k |= DOWN;
    if (b & CELL_PAD_CTRL_LEFT) k |= LEFT;
    if (b & CELL_PAD_CTRL_RIGHT) k |= RIGHT;
    if (b & CELL_PAD_CTRL_CROSS) k |= YES;
    if (b & CELL_PAD_CTRL_CIRCLE) k |= BACK;
    if (game && GetForegroundWindow() == game) {
        static const struct { int vk; unsigned what; } keys[] = {
            {VK_UP, UP}, {VK_DOWN, DOWN}, {VK_LEFT, LEFT}, {VK_RIGHT, RIGHT}, {VK_RETURN, YES}, {'Z', YES}, {VK_ESCAPE, BACK}, {'X', BACK}};
        for (auto& e : keys) if (GetAsyncKeyState(e.vk) & 0x8000) k |= e.what;
    }
    return k;
}

int show(Question& q)
{
    static const bool made = [] {
        WNDCLASSEXW wc{}; wc.cbSize = sizeof wc; wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); wc.lpszClassName = L"ncaa14_question";
        return RegisterClassExW(&wc) != 0;
    }();
    if (!made) return PS3_UI_CLOSED;
    const int n = q.kind == PS3_UI_LIST ? (int)q.rows.size() : q.kind == PS3_UI_YESNO ? 2 : 1;
    HWND w = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"ncaa14_question", L"NCAA Football 14", WS_POPUP,
                             0, 0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!w) return PS3_UI_CLOSED;
    const ULONGLONG start = GetTickCount64();
    RECT was{}; HWND game = nullptr; Look* look = nullptr; int answer = PS3_UI_CLOSED, over = -1;
    unsigned before = ~0u; ULONGLONG again = 0;     /* ~0: what is held when it opens does not count */
    for (int tick = 0;; tick++) {
        MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        if (!game || !IsWindow(game)) game = game_window();
        const RECT r = picture(game);
        if (memcmp(&r, &was, sizeof r)) {           /* opened, moved or resized */
            was = r; g_shown = nullptr; delete look; look = new Look(r.bottom - r.top);
            g_width = look->at(q.kind == PS3_UI_LIST ? 760 : 620);
            if (g_width > r.right - r.left) g_width = r.right - r.left;
            const SIZE s = draw(nullptr, q, *look, g_width);
            g_look = look; g_shown = &q;
            SetWindowPos(w, nullptr, (r.left + r.right - s.cx) / 2, (r.top + r.bottom - s.cy) / 2, s.cx, s.cy,
                         SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
            InvalidateRect(w, nullptr, FALSE);
        }
        /* Right above the game: over everything while the game is in front, else just over the game's own window. */
        const int front = !game || GetForegroundWindow() == game;
        if (front != over || (!front && tick % 32 == 0)) {
            over = front;
            HWND above = front ? HWND_TOPMOST : GetWindow(game, GW_HWNDPREV);
            if (!front) SetWindowPos(w, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            if (above != w) SetWindowPos(w, above ? above : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if (g_close.exchange(false)) break;
        if (q.kind == PS3_UI_NOTICE) {
            if (GetTickCount64() - start > kNoticeMs) break;
            Sleep(8);
            continue;
        }
        const unsigned now = held(game); const ULONGLONG t = GetTickCount64();
        unsigned hit = now & ~before;
        if (hit) again = t + 400;
        else if (now & (UP | DOWN) && t >= again) { hit = now & (UP | DOWN); again = t + 90; }      /* a held arrow goes on */
        before = now;
        const int old = q.pick;
        if (q.kind == PS3_UI_LIST) { if (hit & UP) q.pick--; if (hit & DOWN) q.pick++; }
        else { if (hit & (LEFT | UP)) q.pick--; if (hit & (RIGHT | DOWN)) q.pick++; }
        q.pick = q.pick < 0 ? 0 : q.pick >= n ? n - 1 : q.pick;
        if (g_mouse >= 0) { if (g_mouse < n) { q.pick = g_mouse; hit |= YES; } g_mouse = -1; }
        if (q.pick != old) {
            if (q.pick < q.first) q.first = q.pick;
            if (q.pick >= q.first + kRows) q.first = q.pick - kRows + 1;
            InvalidateRect(w, nullptr, FALSE);
        }
        if (hit & YES) { answer = q.pick; break; }
        if (hit & BACK && q.can_leave) { answer = PS3_UI_LEFT; break; }
        Sleep(8);
    }
    g_shown = nullptr; DestroyWindow(w); delete look;
    return answer;
}

void run(Question* q)
{
    {
        std::lock_guard<std::mutex> one(g_one);
        const bool asks = q->kind != PS3_UI_NOTICE;
        printf("[dialog] %s on screen\n", q->kind == PS3_UI_LIST ? "list" : asks ? "question" : "notice"); fflush(stdout);
        g_mouse = -1;
        if (asks) { ps3_ui_open = 1; cellPad_hold_from_title(1); }
        q->answer = show(*q);
        if (asks) { cellPad_hold_from_title(0); ps3_ui_open = 0; }
        printf("[dialog] answer %d\n", q->answer); fflush(stdout);
    }
    if (q->done) { q->done(q->answer, q->arg); delete q; }
    else if (q->answered) SetEvent(q->answered);
    else delete q;
}

int ask(const ps3_ui_question* in, ps3_ui_done done, void* arg)
{
    auto* q = new Question;
    q->kind = in->kind; q->pick = in->start; q->can_leave = in->can_leave; q->text = wide(in->text); q->done = done; q->arg = arg;
    for (int i = 0; i < in->count; i++) q->rows.push_back({wide(in->rows[i].title), wide(in->rows[i].detail), wide(in->rows[i].when)});
    if (q->kind == PS3_UI_LIST && q->rows.empty()) { delete q; return PS3_UI_LEFT; }
    if (q->kind == PS3_UI_LIST && q->pick >= kRows) q->first = q->pick - kRows + 1;
    const bool wait = !done && q->kind != PS3_UI_NOTICE;
    if (wait) q->answered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread(run, q).detach();
    if (!wait) return 0;
    WaitForSingleObject(q->answered, INFINITE);
    const int a = q->answer;
    CloseHandle(q->answered); delete q;
    return a;
}

void close_it() { if (ps3_ui_open || g_shown) g_close = true; }

void test()
{
    Sleep(8000);
    ps3_ui_question q{};
    q.kind = PS3_UI_OK; q.text = "This is a message with one button.\n\nIt is longer than one line, so that the window has to put the words below each other.";
    ask(&q, nullptr, nullptr);
    q.kind = PS3_UI_YESNO; q.text = "Save over \"Dynasty 1\"?"; q.start = 1; q.can_leave = 1;
    ask(&q, nullptr, nullptr);
    static const ps3_ui_row rows[] = {{"New save", "", ""}, {"Dynasty 1", "Michigan, week 4, 2013", "1/1/2027 7:30 PM"}, {"Dynasty 2", "Ohio State, week 1, 2014", "12/30/2026 9:12 PM"},
        {"Road to Glory", "A quarterback", "12/29/2026 1:02 PM"}, {"Roster", "Names", "12/28/2026 4:45 PM"}, {"Profile", "", "12/27/2026 4:45 PM"}, {"Playbook", "Custom", "12/26/2026 4:45 PM"}};
    q.kind = PS3_UI_LIST; q.text = "Choose a save to load."; q.start = 0; q.rows = rows; q.count = 7;
    ask(&q, nullptr, nullptr);
    q.kind = PS3_UI_NOTICE; q.text = "Disc error detected. Retrying operation."; q.count = 0;
    ask(&q, nullptr, nullptr);
}

} // namespace

/* Called once from main() before the game starts. */
extern "C" void ncaa_dialogs_start(void)
{
    const char* off = getenv("NCAA_DIALOGS");
    if (off && off[0] == '0') { printf("[dialog] off: questions are answered without asking\n"); return; }
    ps3_ui_ask = ask; ps3_ui_close = close_it;
    const char* t = getenv("NCAA_DIALOG_TEST");
    if (t && t[0] == '1') std::thread(test).detach();
}
