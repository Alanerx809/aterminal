// Silnik TUI na czystych kodach ANSI: tryb surowy, odczyt klawiszy,
// alternatywny bufor ekranu, ramki UTF-8 i okienka modalne.
#include "host.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <sstream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <conio.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace tui {

// ============================================================================
//  Podstawy: wyjście, konsola, rozmiar
// ============================================================================
void write(const std::string& s) {
    std::fwrite(s.data(), 1, s.size(), stdout);
    std::fflush(stdout);
}

void init_console() {
#ifdef _WIN32
    static bool done = false;
    if (done) return;
    done = true;
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD m = 0;
    if (GetConsoleMode(h, &m)) SetConsoleMode(h, m | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#endif
}

bool interactive() {
#ifdef _WIN32
    return _isatty(_fileno(stdin)) && _isatty(_fileno(stdout));
#else
    return isatty(0) && isatty(1);
#endif
}

void terminal_size(int& rows, int& cols) {
    rows = 24;
    cols = 80;
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) {
        cols = info.srWindow.Right - info.srWindow.Left + 1;
        rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    }
#else
    struct winsize ws;
    if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        cols = ws.ws_col;
        rows = ws.ws_row;
    }
#endif
}

// ============================================================================
//  UTF-8
// ============================================================================
size_t utf8_len(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++n;
    return n;
}

size_t visible_width(const std::string& s) {
    size_t n = 0;
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '\x1b') {
            ++i;
            if (i < s.size() && s[i] == '[') {
                ++i;
                while (i < s.size() && !(s[i] >= '@' && s[i] <= '~')) ++i;
                if (i < s.size()) ++i;
            }
            continue;
        }
        if (((unsigned char)s[i] & 0xC0) != 0x80) ++n;
        ++i;
    }
    return n;
}

std::string utf8_slice(const std::string& s, size_t from_cp, size_t count_cp) {
    size_t cp = 0, i = 0;
    while (i < s.size() && cp < from_cp) {
        ++i;
        while (i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) ++i;
        ++cp;
    }
    size_t start = i, taken = 0;
    while (i < s.size() && taken < count_cp) {
        ++i;
        while (i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) ++i;
        ++taken;
    }
    return s.substr(start, i - start);
}

// ============================================================================
//  Tryb surowy (RAII, zagnieżdżalny)
// ============================================================================
namespace {
int g_raw_depth = 0;
#ifdef _WIN32
DWORD g_orig_mode = 0;
#else
termios g_orig;
#endif
}  // namespace

RawMode::RawMode() {
    init_console();
    if (!interactive()) return;
    active_ = true;
    if (g_raw_depth++ == 0) {
#ifdef _WIN32
        HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
        GetConsoleMode(h, &g_orig_mode);
        SetConsoleMode(h, g_orig_mode & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT));
#else
        tcgetattr(0, &g_orig);
        termios raw = g_orig;
        raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
        raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        tcsetattr(0, TCSAFLUSH, &raw);
#endif
    }
}

RawMode::~RawMode() {
    if (!active_) return;
    if (--g_raw_depth == 0) {
#ifdef _WIN32
        SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), g_orig_mode);
#else
        tcsetattr(0, TCSAFLUSH, &g_orig);
#endif
    }
}

// ============================================================================
//  Odczyt klawiszy
// ============================================================================
#ifdef _WIN32

static std::deque<int> g_pending;

int read_key() {
    if (!g_pending.empty()) {
        int k = g_pending.front();
        g_pending.pop_front();
        return k;
    }
    int c = _getwch();
    if (c == WEOF) return K_EOF;
    if (c == 0 || c == 0xE0) {
        int c2 = _getwch();
        switch (c2) {
            case 72: return K_UP;
            case 80: return K_DOWN;
            case 75: return K_LEFT;
            case 77: return K_RIGHT;
            case 71: return K_HOME;
            case 79: return K_END;
            case 83: return K_DEL;
            case 73: return K_PGUP;
            case 81: return K_PGDN;
            case 133: return K_F1 + 10;
            case 134: return K_F1 + 11;
            default:
                if (c2 >= 59 && c2 <= 68) return K_F1 + (c2 - 59);
                return K_NONE;
        }
    }
    if (c == 8) return K_BACKSPACE;
    if (c < 128) return c;
    // znak spoza ASCII -> bajty UTF-8 (jak w terminalach POSIX)
    unsigned int cp = (unsigned int)c;
    std::string u;
    if (cp < 0x800) {
        u += (char)(0xC0 | (cp >> 6));
        u += (char)(0x80 | (cp & 0x3F));
    } else {
        u += (char)(0xE0 | (cp >> 12));
        u += (char)(0x80 | ((cp >> 6) & 0x3F));
        u += (char)(0x80 | (cp & 0x3F));
    }
    for (size_t i = 1; i < u.size(); ++i) g_pending.push_back((unsigned char)u[i]);
    return (unsigned char)u[0];
}

#else  // POSIX

static int read_byte(int timeout_ms) {
    if (timeout_ms >= 0) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(0, &fds);
        timeval tv;
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        int r = select(1, &fds, nullptr, nullptr, &tv);
        if (r <= 0) return -1;
    }
    unsigned char c;
    ssize_t n;
    do {
        n = read(0, &c, 1);
    } while (n < 0 && errno == EINTR);
    return n == 1 ? (int)c : -2;
}

int read_key() {
    int c = read_byte(-1);
    if (c < 0) return K_EOF;
    if (c != 27) return c;

    int c1 = read_byte(40);
    if (c1 < 0) return K_ESC;
    if (c1 != '[' && c1 != 'O') return K_ALT + c1;

    std::string params;
    int fin = 0;
    while (true) {
        int d = read_byte(40);
        if (d < 0) return K_ESC;
        if ((d >= '0' && d <= '9') || d == ';') params += (char)d;
        else {
            fin = d;
            break;
        }
    }
    if (c1 == 'O') {
        if (fin >= 'P' && fin <= 'S') return K_F1 + (fin - 'P');
    }
    switch (fin) {
        case 'A': return K_UP;
        case 'B': return K_DOWN;
        case 'C': return K_RIGHT;
        case 'D': return K_LEFT;
        case 'H': return K_HOME;
        case 'F': return K_END;
        case '~': {
            int n = std::atoi(params.c_str());
            switch (n) {
                case 1: case 7: return K_HOME;
                case 4: case 8: return K_END;
                case 3: return K_DEL;
                case 5: return K_PGUP;
                case 6: return K_PGDN;
                case 11: case 12: case 13: case 14: return K_F1 + (n - 11);
                case 15: return K_F1 + 4;
                case 17: case 18: case 19: case 20: case 21: return K_F1 + 5 + (n - 17);
                case 23: return K_F1 + 10;
                case 24: return K_F1 + 11;
                default: return K_NONE;
            }
        }
        default: return K_NONE;
    }
}

#endif

int parse_combo(const std::string& combo) {
    std::vector<std::string> parts;
    std::string cur;
    for (char ch : combo) {
        if (ch == '+') {
            parts.push_back(cur);
            cur.clear();
        } else if (ch != ' ') {
            cur += (char)std::tolower((unsigned char)ch);
        }
    }
    parts.push_back(cur);
    if (parts.back().empty()) return -1;

    bool ctrl = false, alt = false;
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
        if (parts[i] == "ctrl" || parts[i] == "control") ctrl = true;
        else if (parts[i] == "alt") alt = true;
        else return -1;
    }
    const std::string& key = parts.back();

    if (key.size() >= 2 && key[0] == 'f' && std::all_of(key.begin() + 1, key.end(), ::isdigit)) {
        int n = std::atoi(key.c_str() + 1);
        if (n < 1 || n > 12 || ctrl || alt) return -1;
        return K_F1 + n - 1;
    }
    if (key.size() != 1) return -1;
    char c = key[0];
    int code = -1;
    if (ctrl && !alt) {
        if (c < 'a' || c > 'z') return -1;
        code = c - 'a' + 1;
    } else if (alt && !ctrl) {
        code = K_ALT + c;
    } else {
        return -1;  // goły znak kolidowałby z pisaniem
    }
    // zarezerwowane: Ctrl+C, Ctrl+D, Ctrl+H, Ctrl+I(Tab), Ctrl+J/M(Enter)
    if (code == 3 || code == 4 || code == 8 || code == 9 || code == 10 || code == 13) return -1;
    return code;
}

// ============================================================================
//  Rysowanie okienek
// ============================================================================
namespace {

const char* const BORDER = "\x1b[36m";
const char* const RESET = "\x1b[0m";

struct AltScreen {
    AltScreen() { write("\x1b[?1049h\x1b[?25l"); }
    ~AltScreen() { write("\x1b[?25h\x1b[?1049l"); }
};

std::string repeat(const std::string& s, size_t n) {
    std::string r;
    for (size_t i = 0; i < n; ++i) r += s;
    return r;
}
size_t sub(size_t a, size_t b) { return a > b ? a - b : 0; }
std::string pad(const std::string& s, size_t w) {
    size_t l = utf8_len(s);
    if (l >= w) return utf8_slice(s, 0, w);
    return s + std::string(w - l, ' ');
}
std::string at(int r, int c) { return "\x1b[" + std::to_string(r) + ";" + std::to_string(c) + "H"; }

// body: linie o szerokości dokładnie `inner` (mogą zawierać ANSI)
std::string frame(const std::string& title, const std::vector<std::string>& body, const std::string& sep,
                  const std::string& footer, size_t inner, int rows, int cols) {
    size_t width = inner + 2, height = body.size() + 4;
    int r = std::max(1, (rows - (int)height) / 2 + 1);
    int c = std::max(1, (cols - (int)width) / 2 + 1);
    std::string o = "\x1b[2J";
    auto line = [&](const std::string& inside) {
        o += at(r++, c) + BORDER + "│" + RESET + inside + BORDER + "│" + RESET;
    };
    std::string t = utf8_slice(title, 0, sub(inner, 3));
    o += at(r++, c) + BORDER + "╭─ " + "\x1b[1m" + t + RESET + BORDER + " " +
         repeat("─", sub(inner, utf8_len(t) + 3)) + "╮" + RESET;
    for (const auto& b : body) line(b);
    if (sep.empty()) {
        o += at(r++, c) + BORDER + "├" + repeat("─", inner) + "┤" + RESET;
    } else {
        std::string s = utf8_slice(sep, 0, sub(inner, 3));
        o += at(r++, c) + BORDER + "├─ " + RESET + "\x1b[90m" + s + RESET + BORDER + " " +
             repeat("─", sub(inner, utf8_len(s) + 3)) + "┤" + RESET;
    }
    line("\x1b[90m" + pad(" " + footer, inner) + RESET);
    o += at(r++, c) + BORDER + "╰" + repeat("─", inner) + "╯" + RESET;
    return o;
}

std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> v;
    std::string cur;
    std::stringstream ss(s);
    while (std::getline(ss, cur)) v.push_back(cur);
    if (v.empty()) v.push_back("");
    return v;
}

// ---- Fallbacki, gdy stdin/stdout nie jest terminalem ----------------------
std::vector<std::string> fallback_checkbox(const std::string& title, const std::vector<std::string>& options) {
    std::cout << title << "\n";
    for (size_t i = 0; i < options.size(); ++i) std::cout << "  " << (i + 1) << ") " << options[i] << "\n";
    std::cout << "Podaj numery po przecinku (lub 'all'): " << std::flush;
    std::string line;
    std::getline(std::cin, line);
    std::vector<std::string> res;
    if (line == "all") return options;
    for (char& ch : line)
        if (ch == ',') ch = ' ';
    std::stringstream ss(line);
    size_t n;
    std::vector<bool> on(options.size(), false);
    while (ss >> n)
        if (n >= 1 && n <= options.size()) on[n - 1] = true;
    for (size_t i = 0; i < options.size(); ++i)
        if (on[i]) res.push_back(options[i]);
    return res;
}

}  // namespace

// ============================================================================
//  Okienko z checkboxami
// ============================================================================
std::vector<std::string> checkbox_modal(const std::string& title, const std::vector<std::string>& options) {
    std::vector<std::string> result;
    if (options.empty()) return result;
    if (!interactive()) return fallback_checkbox(title, options);

    RawMode raw;
    AltScreen alt;
    const size_t n = options.size();
    std::vector<bool> sel(n, false);
    size_t cur = 0, top = 0;
    const std::string footer = "↑↓ ruch · Spacja zaznacz · A wszystko · Enter OK · Esc anuluj";

    size_t optw = 0;
    for (const auto& o : options) optw = std::max(optw, utf8_len(o));

    while (true) {
        int rows, cols;
        terminal_size(rows, cols);
        size_t maxvis = std::min<size_t>(n, (size_t)std::max(3, rows - 8));
        if (cur < top) top = cur;
        if (cur >= top + maxvis) top = cur - maxvis + 1;

        size_t inner = std::max({optw + 8, utf8_len(footer) + 2, utf8_len(title) + 3});
        inner = std::min<size_t>(inner, (size_t)std::max(24, cols - 4));

        std::vector<std::string> body;
        for (size_t i = top; i < top + maxvis; ++i) {
            std::string txt = std::string(" ") + (i == cur ? "▸" : " ") + " [" + (sel[i] ? "x" : " ") + "] " + options[i];
            std::string l = pad(txt, inner);
            if (i == cur) l = "\x1b[7m" + l + RESET;
            body.push_back(l);
        }
        size_t count = (size_t)std::count(sel.begin(), sel.end(), true);
        std::string sep = "zaznaczono " + std::to_string(count) + "/" + std::to_string(n);
        write(frame(title, body, sep, footer, inner, rows, cols));

        int k = read_key();
        if (k == K_EOF || k == K_ESC || k == 3 || k == 'q') return {};
        if (k == K_UP || k == 'k') cur = (cur == 0) ? n - 1 : cur - 1;
        else if (k == K_DOWN || k == 'j') cur = (cur + 1) % n;
        else if (k == K_HOME) cur = 0;
        else if (k == K_END) cur = n - 1;
        else if (k == ' ') sel[cur] = !sel[cur];
        else if (k == 'a' || k == 'A') {
            bool all = std::all_of(sel.begin(), sel.end(), [](bool b) { return b; });
            std::fill(sel.begin(), sel.end(), !all);
        } else if (k == K_ENTER || k == 10) {
            for (size_t i = 0; i < n; ++i)
                if (sel[i]) result.push_back(options[i]);
            return result;
        }
    }
}

// ============================================================================
//  Okienko Tak / Nie
// ============================================================================
bool confirm_modal(const std::string& title, const std::string& question) {
    if (!interactive()) {
        std::cout << title << "\n" << question << " [y/n]: " << std::flush;
        std::string l;
        std::getline(std::cin, l);
        return !l.empty() && (l[0] == 'y' || l[0] == 'Y' || l[0] == 't' || l[0] == 'T');
    }
    RawMode raw;
    AltScreen alt;
    bool yes = false;
    const std::string footer = "←→ wybór · T/Y tak · N nie · Enter OK";
    auto lines = split_lines(question);
    size_t inner = std::max<size_t>(26, std::max(utf8_len(footer) + 2, utf8_len(title) + 3));
    for (auto& l : lines) inner = std::max(inner, utf8_len(l) + 2);

    while (true) {
        int rows, cols;
        terminal_size(rows, cols);
        inner = std::min<size_t>(inner, (size_t)std::max(26, cols - 4));
        std::vector<std::string> body;
        body.push_back(pad("", inner));
        for (auto& l : lines) body.push_back(pad(" " + l, inner));
        body.push_back(pad("", inner));
        const size_t btn_w = 17;  // "[ Tak ]   [ Nie ]"
        size_t lp = sub(inner, btn_w) / 2, rest = sub(inner, btn_w + lp);
        std::string b_yes = yes ? "\x1b[7m[ Tak ]\x1b[0m" : "[ Tak ]";
        std::string b_no = !yes ? "\x1b[7m[ Nie ]\x1b[0m" : "[ Nie ]";
        body.push_back(std::string(lp, ' ') + b_yes + "   " + b_no + std::string(rest, ' '));
        body.push_back(pad("", inner));
        write(frame(title, body, "", footer, inner, rows, cols));

        int k = read_key();
        if (k == K_EOF || k == K_ESC || k == 3 || k == 'n' || k == 'N') return false;
        if (k == 'y' || k == 'Y' || k == 't' || k == 'T') return true;
        if (k == K_LEFT || k == K_RIGHT || k == K_TAB || k == 'h' || k == 'l') yes = !yes;
        else if (k == K_ENTER || k == 10) return yes;
    }
}

// ============================================================================
//  Okienko z polem tekstowym
// ============================================================================
std::string input_modal(const std::string& prompt, bool* ok) {
    if (ok) *ok = false;
    if (!interactive()) {
        std::cout << prompt << " " << std::flush;
        std::string l;
        if (!std::getline(std::cin, l)) return "";
        if (ok) *ok = true;
        return l;
    }
    RawMode raw;
    AltScreen alt;
    std::string text;
    const std::string footer = "Enter OK · Esc anuluj · Ctrl+U czyść";
    auto lines = split_lines(prompt);
    size_t inner = std::max<size_t>(44, utf8_len(footer) + 2);
    for (auto& l : lines) inner = std::max(inner, utf8_len(l) + 2);

    while (true) {
        int rows, cols;
        terminal_size(rows, cols);
        inner = std::min<size_t>(inner, (size_t)std::max(26, cols - 4));
        std::vector<std::string> body;
        body.push_back(pad("", inner));
        for (auto& l : lines) body.push_back(pad(" " + l, inner));
        body.push_back(pad("", inner));
        size_t maxtext = sub(inner, 5);
        size_t len = utf8_len(text);
        std::string shown = len > maxtext ? utf8_slice(text, len - maxtext, maxtext) : text;
        body.push_back(pad(" › " + shown + "▏", inner));
        body.push_back(pad("", inner));
        write(frame("Wprowadź dane", body, "", footer, inner, rows, cols));

        int k = read_key();
        if (k == K_EOF || k == K_ESC || k == 3) return "";
        if (k == K_ENTER || k == 10) {
            if (ok) *ok = true;
            return text;
        }
        if (k == K_BACKSPACE) {
            while (!text.empty() && ((unsigned char)text.back() & 0xC0) == 0x80) text.pop_back();
            if (!text.empty()) text.pop_back();
        } else if (k == 21) {
            text.clear();
        } else if (k >= 32 && k < 256 && k != 127) {
            text += (char)k;
        }
    }
}

}  // namespace tui
