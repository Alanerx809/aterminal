// moj-shell – pętla REPL, edytor linii, IntelliSense, skróty klawiszowe i uruchamianie procesów.
#include "host.hpp"

#include <algorithm>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

static const char* const kVersion = "1.0.0";

// ============================================================================
//  Narzędzia
// ============================================================================
namespace host {

std::vector<std::string> split_args(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool in_tok = false, inq = false;
    char q = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (inq) {
            if (c == q) inq = false;
#ifndef _WIN32
            else if (c == '\\' && q == '"' && i + 1 < line.size() && (line[i + 1] == '"' || line[i + 1] == '\\')) cur += line[++i];
#endif
            else cur += c;
        } else if (c == '"' || c == '\'') {
            inq = true;
            q = c;
            in_tok = true;
        }
#ifndef _WIN32
        else if (c == '\\' && i + 1 < line.size()) {
            cur += line[++i];
            in_tok = true;
        }
#endif
        else if (c == ' ' || c == '\t') {
            if (in_tok) out.push_back(cur);
            cur.clear();
            in_tok = false;
        } else {
            cur += c;
            in_tok = true;
        }
    }
    if (in_tok) out.push_back(cur);
    return out;
}

}  // namespace host

static void replace_all(std::string& s, const std::string& from, const std::string& to) {
    for (size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
}

static std::string current_dir() {
    std::error_code ec;
    auto p = fs::current_path(ec);
    return ec ? "?" : p.string();
}

static std::string pretty_cwd() {
    std::string c = current_dir(), h = host::home_dir();
    if (!h.empty() && h != "." && c.rfind(h, 0) == 0 && (c.size() == h.size() || c[h.size()] == '/' || c[h.size()] == '\\'))
        return "~" + c.substr(h.size());
    return c;
}

static std::string user_name() {
    const char* u = std::getenv("USER");
    if (!u || !*u) u = std::getenv("USERNAME");
    return (u && *u) ? u : "user";
}

static std::string expand_prompt() {
    std::string p = host::state().prompt;
    replace_all(p, "{cwd}", pretty_cwd());
    replace_all(p, "{user}", user_name());
    return p;
}

static std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// ============================================================================
//  Historia
// ============================================================================
static std::vector<std::string> g_history;
static std::string history_file() { return host::data_dir() + "/history"; }

static void load_history() {
    std::ifstream f(history_file());
    std::string l;
    while (std::getline(f, l))
        if (!l.empty()) g_history.push_back(l);
    if (g_history.size() > 1000) g_history.erase(g_history.begin(), g_history.end() - 1000);
}

static void add_history(const std::string& line) {
    if (line.empty() || (!g_history.empty() && g_history.back() == line)) return;
    g_history.push_back(line);
    std::ofstream(history_file(), std::ios::app) << line << "\n";
}

// ============================================================================
//  IntelliSense
// ============================================================================
namespace {

struct Tok {
    std::vector<std::string> done;  // zakończone tokeny (bez cudzysłowów)
    std::string cur;                // token w trakcie wpisywania
    size_t cur_start = 0;           // indeks w buforze, gdzie zaczyna się cur
};

Tok tokenize_prefix(const std::string& p) {
    Tok t;
    std::string cur;
    bool in_tok = false, inq = false;
    char q = 0;
    size_t start = 0;
    for (size_t i = 0; i < p.size(); ++i) {
        char c = p[i];
        if (!in_tok) {
            if (c == ' ' || c == '\t') continue;
            in_tok = true;
            start = i;
            cur.clear();
        }
        if (inq) {
            if (c == q) inq = false;
            else cur += c;
        } else if (c == '"' || c == '\'') {
            inq = true;
            q = c;
        } else if (c == ' ' || c == '\t') {
            t.done.push_back(cur);
            in_tok = false;
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (in_tok) {
        t.cur = cur;
        t.cur_start = start;
    } else {
        t.cur.clear();
        t.cur_start = p.size();
    }
    return t;
}

struct Completion {
    std::vector<std::string> items;
    size_t token_start = 0;
    std::string token;
};

const std::vector<std::string>& path_executables() {
    static std::vector<std::string> cache;
    static bool loaded = false;
    if (loaded) return cache;
    loaded = true;
    const char* env = std::getenv("PATH");
    if (!env) return cache;
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    std::set<std::string> names;
    std::stringstream ss(env);
    std::string dir;
    while (std::getline(ss, dir, sep)) {
        if (dir.empty()) continue;
        try {
            std::error_code ec;
            fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
            if (ec) continue;
            for (; it != fs::directory_iterator(); it.increment(ec)) {
                if (ec) break;
                std::string name = it->path().filename().string();
#ifdef _WIN32
                std::string ext = lower(it->path().extension().string());
                if (ext != ".exe" && ext != ".bat" && ext != ".cmd" && ext != ".com") continue;
                name = it->path().stem().string();
#else
                std::error_code e2;
                auto st = it->status(e2);
                if (e2 || !fs::is_regular_file(st)) continue;
                if ((st.permissions() & (fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec)) ==
                    fs::perms::none)
                    continue;
#endif
                names.insert(name);
            }
        } catch (...) {
        }
    }
    cache.assign(names.begin(), names.end());
    return cache;
}

void complete_paths(const std::string& cur, bool dirs_only, std::set<std::string>& out) {
    std::string dirpart, base;
    size_t sl = cur.find_last_of("/\\");
    if (sl == std::string::npos) base = cur;
    else {
        dirpart = cur.substr(0, sl + 1);
        base = cur.substr(sl + 1);
    }
    std::string real = dirpart.empty() ? "." : dirpart;
    if (!real.empty() && real[0] == '~') real = host::home_dir() + real.substr(1);
    try {
        std::error_code ec;
        fs::directory_iterator it(real, fs::directory_options::skip_permission_denied, ec);
        if (ec) return;
        size_t count = 0;
        for (; it != fs::directory_iterator() && count < 500; it.increment(ec), ++count) {
            if (ec) break;
            std::string name = it->path().filename().string();
            if (name.compare(0, base.size(), base) != 0) continue;
            if (!name.empty() && name[0] == '.' && (base.empty() || base[0] != '.')) continue;
            std::error_code e2;
            bool d = it->is_directory(e2);
            if (dirs_only && !d) continue;
            out.insert(dirpart + name + (d ? "/" : ""));
        }
    } catch (...) {
    }
}

const std::map<std::string, std::vector<std::string>> kKnownFlags = {
    {"ls", {"-l", "-a", "-la", "-lh", "-R", "-t"}},
    {"grep", {"-i", "-r", "-n", "-v", "-E", "-l"}},
    {"rm", {"-r", "-f", "-rf", "-i"}},
    {"cp", {"-r", "-v", "-i", "-a"}},
    {"mv", {"-v", "-i", "-f"}},
    {"mkdir", {"-p", "-v"}},
    {"cat", {"-n", "-A"}},
    {"make", {"-j", "-B", "-C", "-n"}},
    {"g++", {"-o", "-c", "-Wall", "-Wextra", "-O2", "-g", "-std=c++20", "-shared", "-fPIC"}},
    {"gcc", {"-o", "-c", "-Wall", "-Wextra", "-O2", "-g", "-shared", "-fPIC"}},
    {"cmake", {"-S", "-B", "--build", "--install", "-G", "-DCMAKE_BUILD_TYPE="}},
    {"curl", {"-L", "-o", "-O", "-s", "-S", "-f", "-H", "-X", "-d"}},
    {"git", {"--version", "--help", "-C"}},
};
const std::map<std::string, std::vector<std::string>> kSubcommands = {
    {"git", {"status", "add", "commit", "push", "pull", "clone", "checkout", "branch", "log", "diff", "merge", "rebase", "stash", "init"}},
};
const std::vector<std::string> kPlgSub = {"list", "get", "install", "config", "rm", "reload", "help"};

Completion compute_completions(const std::string& prefix) {
    Completion r;
    Tok t = tokenize_prefix(prefix);
    r.token = t.cur;
    r.token_start = t.cur_start;
    std::set<std::string> out;
    auto add = [&](const std::string& s) {
        if (s.compare(0, t.cur.size(), t.cur) == 0) out.insert(s);
    };
    auto& st = host::state();
    bool pathlike = !t.cur.empty() && (t.cur.find('/') != std::string::npos || t.cur.find('\\') != std::string::npos ||
                                       t.cur[0] == '.' || t.cur[0] == '~');

    if (t.done.empty()) {
        if (pathlike) {
            complete_paths(t.cur, false, out);
        } else {
            for (const char* b : {"cd", "exit", "help", "plg"}) add(b);
            for (auto& kv : st.commands) add(kv.first);
            if (!t.cur.empty())
                for (auto& n : path_executables()) add(n);
        }
    } else {
        const std::string& cmd = t.done[0];
        if (cmd == "plg") {
            if (t.done.size() == 1) {
                for (auto& s : kPlgSub) add(s);
            } else if (t.done.size() == 2) {
                const std::string& sub = t.done[1];
                if (sub == "get" || sub == "install")
                    for (auto& n : plg::available_names()) add(n);
                else if (sub == "config" || sub == "rm" || sub == "reload")
                    for (auto& n : plugins::installed_names()) add(n);
            }
        } else {
            std::vector<std::string> flags;
            auto rc = st.commands.find(cmd);
            if (rc != st.commands.end()) flags = rc->second.flags;
            auto kf = kKnownFlags.find(cmd);
            if (kf != kKnownFlags.end()) flags.insert(flags.end(), kf->second.begin(), kf->second.end());

            if (!t.cur.empty() && t.cur[0] == '-') {
                for (auto& f : flags) add(f);
            } else {
                if (t.cur.empty() && rc != st.commands.end())
                    for (auto& f : flags) add(f);
                if (t.done.size() == 1) {
                    auto sc = kSubcommands.find(cmd);
                    if (sc != kSubcommands.end())
                        for (auto& s : sc->second) add(s);
                }
                complete_paths(t.cur, cmd == "cd", out);
            }
        }
    }
    r.items.assign(out.begin(), out.end());
    return r;
}

std::string common_prefix(const std::vector<std::string>& v) {
    if (v.empty()) return "";
    std::string p = v[0];
    for (auto& s : v) {
        size_t i = 0;
        while (i < p.size() && i < s.size() && p[i] == s[i]) ++i;
        p.resize(i);
    }
    while (!p.empty() && ((unsigned char)p.back() & 0x80)) p.pop_back();  // nie tnij znaków UTF-8
    return p;
}

size_t prev_cp(const std::string& s, size_t p) {
    if (p == 0) return 0;
    --p;
    while (p > 0 && ((unsigned char)s[p] & 0xC0) == 0x80) --p;
    return p;
}
size_t next_cp(const std::string& s, size_t p) {
    if (p >= s.size()) return s.size();
    ++p;
    while (p < s.size() && ((unsigned char)s[p] & 0xC0) == 0x80) ++p;
    return p;
}

// ============================================================================
//  Edytor linii
// ============================================================================
class LineEditor {
public:
    bool read(const std::string& initial, std::string& out);

private:
    std::string buf;
    size_t pos = 0;
    bool popup_open = false;
    std::vector<std::string> popup_items;
    size_t popup_sel = 0;
    Completion popup_cmp;
    size_t hist_pos = 0;
    std::string saved;
    std::unique_ptr<tui::RawMode> raw;

    std::string compute_ghost();
    void render(bool final_ = false);
    void apply_item(const std::string& item, const Completion& c);
    void refresh_popup();
    bool try_shortcut(int k);
    void insert_text(const std::string& s) {
        buf.insert(pos, s);
        pos += s.size();
    }
};

std::string LineEditor::compute_ghost() {
    if (buf.empty()) return "";
    for (size_t i = g_history.size(); i-- > 0;) {
        const auto& h = g_history[i];
        if (h.size() > buf.size() && h.compare(0, buf.size(), buf) == 0) return h.substr(buf.size());
    }
    Completion c = compute_completions(buf);
    if (c.token.empty()) return "";
    for (auto& it : c.items)
        if (it.size() > c.token.size() && it.compare(0, c.token.size(), c.token) == 0 && it.find(' ') == std::string::npos)
            return it.substr(c.token.size());
    return "";
}

void LineEditor::render(bool final_) {
    int rows, cols;
    tui::terminal_size(rows, cols);
    std::string prompt = expand_prompt();
    size_t pw = tui::visible_width(prompt);
    size_t avail = cols > (int)pw + 2 ? (size_t)cols - pw - 1 : 10;
    size_t total_cp = tui::utf8_len(buf);
    size_t cur_cp = final_ ? total_cp : tui::utf8_len(buf.substr(0, pos));
    size_t start = cur_cp + 1 > avail ? cur_cp + 1 - avail : 0;
    std::string shown = (start == 0 && total_cp <= avail) ? buf : tui::utf8_slice(buf, start, avail);

    std::string o = "\r" + prompt + shown;
    if (!final_ && !popup_open && pos == buf.size() && start == 0) {
        std::string ghost = compute_ghost();
        if (!ghost.empty() && total_cp + tui::utf8_len(ghost) < avail) o += "\x1b[90m" + ghost + "\x1b[0m";
    }
    o += "\x1b[J";

    int lines = 0;
    if (!final_ && popup_open && !popup_items.empty()) {
        const size_t win = 8;
        size_t first = popup_sel >= win ? popup_sel - win + 1 : 0;
        size_t last = std::min(popup_items.size(), first + win);
        size_t w = 0;
        for (size_t i = first; i < last; ++i) w = std::max(w, tui::utf8_len(popup_items[i]));
        w = std::min<size_t>(w, cols > 6 ? (size_t)cols - 4 : 10);
        for (size_t i = first; i < last; ++i) {
            std::string item = tui::utf8_slice(popup_items[i], 0, w);
            item += std::string(w - tui::utf8_len(item), ' ');
            o += "\r\n" + std::string(i == popup_sel ? "\x1b[7m" : "\x1b[90m") + " " + item + " \x1b[0m";
            ++lines;
        }
        if (popup_items.size() > win) {
            o += "\r\n\x1b[90m  " + std::to_string(popup_sel + 1) + "/" + std::to_string(popup_items.size()) + "\x1b[0m";
            ++lines;
        }
    }
    if (lines) o += "\x1b[" + std::to_string(lines) + "A";
    size_t col = pw + (cur_cp - start);
    o += "\r";
    if (col) o += "\x1b[" + std::to_string(col) + "C";
    tui::write(o);
}

void LineEditor::apply_item(const std::string& item, const Completion& c) {
    bool dir = !item.empty() && (item.back() == '/' || item.back() == '\\');
    bool quoted = c.token_start < pos && (buf[c.token_start] == '"' || buf[c.token_start] == '\'');
    bool needq = quoted || item.find(' ') != std::string::npos;
    std::string repl;
    if (needq) repl = "\"" + item + (dir ? "" : "\" ");
    else repl = item + (dir ? "" : " ");
    buf = buf.substr(0, c.token_start) + repl + buf.substr(pos);
    pos = c.token_start + repl.size();
}

void LineEditor::refresh_popup() {
    if (!popup_open) return;
    popup_cmp = compute_completions(buf.substr(0, pos));
    popup_items = popup_cmp.items;
    popup_sel = 0;
    if (popup_items.empty()) popup_open = false;
}

bool LineEditor::try_shortcut(int k) {
    auto& sc = host::state().shortcuts;
    auto it = std::find_if(sc.begin(), sc.end(), [&](const host::Shortcut& s) { return s.key == k; });
    if (it == sc.end()) return false;
    ShortcutCallback fn = it->fn;  // kopia – callback może zmienić listę skrótów
    popup_open = false;
    tui::write("\r\x1b[J");  // zwolnij linię promptu na wyjście skrótu
    raw.reset();             // tryb zwykły: skrót może uruchamiać procesy
    try {
        fn();
    } catch (const std::exception& e) {
        std::cerr << "✗ Wyjątek w skrócie: " << e.what() << "\n";
    } catch (...) {
        std::cerr << "✗ Nieznany wyjątek w skrócie\n";
    }
    raw = std::make_unique<tui::RawMode>();
    auto& pending = host::state().pending_input;
    if (!pending.empty()) {
        insert_text(pending);
        pending.clear();
    }
    return true;
}

bool LineEditor::read(const std::string& initial, std::string& out) {
    buf = initial;
    pos = buf.size();
    popup_open = false;
    hist_pos = g_history.size();
    saved.clear();

    if (!tui::interactive()) {  // wejście z potoku / pliku
        if (!std::getline(std::cin, out)) return false;
        if (!out.empty() && out.back() == '\r') out.pop_back();
        return true;
    }

    raw = std::make_unique<tui::RawMode>();
    render();
    while (true) {
        int k = tui::read_key();
        if (k == tui::K_EOF) {
            raw.reset();
            tui::write("\r\n");
            return false;
        }
        if (k == tui::K_NONE) continue;
        if (try_shortcut(k)) {
            render();
            continue;
        }

        switch (k) {
            case tui::K_ENTER:
            case 10: {
                if (popup_open && popup_sel < popup_items.size()) {
                    apply_item(popup_items[popup_sel], popup_cmp);
                    popup_open = false;
                    break;
                }
                popup_open = false;
                render(true);
                raw.reset();
                tui::write("\r\n");
                out = buf;
                return true;
            }
            case tui::K_TAB: {
                if (popup_open) {
                    popup_sel = (popup_sel + 1) % popup_items.size();
                    break;
                }
                Completion c = compute_completions(buf.substr(0, pos));
                if (c.items.empty()) break;
                if (c.items.size() == 1) {
                    apply_item(c.items[0], c);
                    break;
                }
                std::string lcp = common_prefix(c.items);
                if (lcp.size() > c.token.size()) {
                    std::string lead;
                    if (c.token_start < pos && (buf[c.token_start] == '"' || buf[c.token_start] == '\''))
                        lead = std::string(1, buf[c.token_start]);
                    buf = buf.substr(0, c.token_start) + lead + lcp + buf.substr(pos);
                    pos = c.token_start + lead.size() + lcp.size();
                } else {
                    popup_open = true;
                    popup_items = c.items;
                    popup_sel = 0;
                    popup_cmp = c;
                }
                break;
            }
            case tui::K_ESC:
                popup_open = false;
                break;
            case tui::K_UP:
                if (popup_open) {
                    popup_sel = popup_sel == 0 ? popup_items.size() - 1 : popup_sel - 1;
                } else if (hist_pos > 0) {
                    if (hist_pos == g_history.size()) saved = buf;
                    buf = g_history[--hist_pos];
                    pos = buf.size();
                }
                break;
            case tui::K_DOWN:
                if (popup_open) {
                    popup_sel = (popup_sel + 1) % popup_items.size();
                } else if (hist_pos < g_history.size()) {
                    ++hist_pos;
                    buf = hist_pos == g_history.size() ? saved : g_history[hist_pos];
                    pos = buf.size();
                }
                break;
            case tui::K_LEFT:
                popup_open = false;
                pos = prev_cp(buf, pos);
                break;
            case tui::K_RIGHT:
            case tui::K_END:
            case 5:  // Ctrl+E
                popup_open = false;
                if (pos == buf.size()) {
                    std::string g = compute_ghost();  // przyjmij szarą podpowiedź
                    if (!g.empty()) {
                        buf += g;
                        pos = buf.size();
                    }
                } else if (k == tui::K_RIGHT) {
                    pos = next_cp(buf, pos);
                } else {
                    pos = buf.size();
                }
                break;
            case tui::K_HOME:
            case 1:  // Ctrl+A
                popup_open = false;
                pos = 0;
                break;
            case tui::K_BACKSPACE:
                if (pos > 0) {
                    size_t p = prev_cp(buf, pos);
                    buf.erase(p, pos - p);
                    pos = p;
                    refresh_popup();
                }
                break;
            case tui::K_DEL:
                if (pos < buf.size()) {
                    buf.erase(pos, next_cp(buf, pos) - pos);
                    refresh_popup();
                }
                break;
            case 4:  // Ctrl+D
                if (buf.empty()) {
                    raw.reset();
                    tui::write("\r\n");
                    return false;
                }
                if (pos < buf.size()) buf.erase(pos, next_cp(buf, pos) - pos);
                break;
            case 3:  // Ctrl+C
                popup_open = false;
                buf += "^C";
                render(true);
                raw.reset();
                tui::write("\r\n");
                out.clear();
                return true;
            case 21:  // Ctrl+U
                buf.erase(0, pos);
                pos = 0;
                popup_open = false;
                break;
            case 11:  // Ctrl+K
                buf.erase(pos);
                popup_open = false;
                break;
            case 23: {  // Ctrl+W
                size_t p = pos;
                while (p > 0 && buf[p - 1] == ' ') --p;
                while (p > 0 && buf[p - 1] != ' ') --p;
                buf.erase(p, pos - p);
                pos = p;
                popup_open = false;
                break;
            }
            case 12:  // Ctrl+L
                tui::write("\x1b[H\x1b[2J");
                break;
            default:
                if (k >= 32 && k < 256 && k != 127) {
                    insert_text(std::string(1, (char)k));
                    refresh_popup();
                }
                break;
        }
        render();
    }
}

}  // namespace

// ============================================================================
//  Wykonywanie komend
// ============================================================================
static void print_help() {
    auto& st = host::state();
    std::cout << "\x1b[1mmoj-shell " << kVersion << "\x1b[0m – wbudowane: cd, exit, help, plg\n";
    if (!st.commands.empty()) {
        std::cout << "\nKomendy pluginów:\n";
        for (auto& kv : st.commands) {
            std::cout << "  " << kv.first;
            for (auto& f : kv.second.flags) std::cout << " " << f;
            std::cout << "   \x1b[90m[" << kv.second.owner << "]\x1b[0m\n";
        }
    }
    if (!st.shortcuts.empty()) {
        std::cout << "\nSkróty:\n";
        for (auto& s : st.shortcuts) std::cout << "  " << s.label << "   \x1b[90m[" << s.owner << "]\x1b[0m\n";
    }
    std::cout << "\nTab – autouzupełnianie/lista, → lub End – przyjmij szarą podpowiedź, ↑↓ – historia.\n"
                 "Pozostałe komendy są uruchamiane jako zwykłe procesy systemowe.\n";
}

static void builtin_cd(const std::vector<std::string>& args) {
    static std::string prev;
    std::string target = args.empty() ? host::home_dir() : args[0];
    if (target == "-") target = prev.empty() ? current_dir() : prev;
    if (!target.empty() && target[0] == '~') target = host::home_dir() + target.substr(1);
    std::string before = current_dir();
    std::error_code ec;
    fs::current_path(target, ec);
    if (ec) std::cerr << "cd: " << target << ": " << ec.message() << "\n";
    else prev = before;
}

static void dispatch(std::string line) {
    auto& st = host::state();

    // hooki (preprocesory) – na kopii, bo hook może coś rejestrować
    auto hooks = st.hooks;
    for (auto& h : hooks) {
        try {
            line = h.fn(line);
        } catch (const std::exception& e) {
            std::cerr << "✗ Wyjątek w hooku [" << h.owner << "]: " << e.what() << "\n";
        } catch (...) {
            std::cerr << "✗ Nieznany wyjątek w hooku [" << h.owner << "]\n";
        }
        if (line.empty()) return;  // hook anulował komendę
    }

    auto tokens = host::split_args(line);
    if (tokens.empty()) return;
    const std::string cmd = tokens[0];
    std::vector<std::string> args(tokens.begin() + 1, tokens.end());

    if (cmd == "exit" || cmd == "quit") {
        st.running = false;
        if (!args.empty()) st.exit_code = std::atoi(args[0].c_str());
    } else if (cmd == "cd") {
        builtin_cd(args);
    } else if (cmd == "help") {
        print_help();
    } else if (cmd == "plg") {
        plg::run(args);
    } else if (auto it = st.commands.find(cmd); it != st.commands.end()) {
        CommandCallback fn = it->second.fn;  // kopia – komenda może wyładować własny plugin
        try {
            fn(args);
        } catch (const std::exception& e) {
            std::cerr << "✗ Wyjątek w komendzie '" << cmd << "': " << e.what() << "\n";
        } catch (...) {
            std::cerr << "✗ Nieznany wyjątek w komendzie '" << cmd << "'\n";
        }
    } else {
        int rc = host::shell_exec(line);  // prawdziwy proces systemowy (potoki, przekierowania działają)
        if (rc == 127) std::cerr << "moj-shell: nie znaleziono komendy: " << cmd << "\n";
    }
}

// ============================================================================
//  main
// ============================================================================
int main(int argc, char** argv) {
    tui::init_console();
#ifndef _WIN32
    struct sigaction sa {};
    sa.sa_handler = [](int) {};  // nie ginie na Ctrl+C, ale dzieci dziedziczą domyślną obsługę
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
#endif

    if (argc >= 2 && (std::string(argv[1]) == "--version" || std::string(argv[1]) == "-v")) {
        std::cout << "moj-shell " << kVersion << "\n";
        return 0;
    }

    host::state().prompt = host::default_prompt();
    plugins::init();

    if (argc >= 3 && std::string(argv[1]) == "-c") {  // tryb nieinteraktywny: moj-shell -c "plg list"
        dispatch(argv[2]);
        return host::state().exit_code;
    }

    load_history();
    if (tui::interactive())
        std::cout << "\x1b[1mmoj-shell " << kVersion << "\x1b[0m – wpisz 'help'. Tab: podpowiedzi, 'plg list': paczki.\n";

    LineEditor editor;
    auto& st = host::state();
    while (st.running) {
        plugins::scan();  // hot-reload zmienionych / nowych pluginów
        std::string initial = st.pending_input;
        st.pending_input.clear();
        std::string line;
        if (!editor.read(initial, line)) break;  // EOF / Ctrl+D
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        add_history(line);
        dispatch(line);
    }
    return st.exit_code;
}
