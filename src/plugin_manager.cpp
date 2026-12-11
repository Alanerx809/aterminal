// Menedżer pluginów: stan hosta, kontekst SDK, kompilacja w locie (g++ -shared -fPIC),
// dlopen/LoadLibrary, hot-reload i zarządzanie cyklem życia.
#include "host.hpp"

#include "embedded.hpp"  // generowany przez CMake: kEmbeddedSdkHeader, kEmbeddedVisualBuild

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/wait.h>
#endif

namespace fs = std::filesystem;

// ============================================================================
//  host:: – stan, ścieżki, narzędzia, konfiguracja, kontekst SDK
// ============================================================================
namespace host {

State& state() {
    static State s;
    return s;
}

std::string default_prompt() {
    return "\x1b[1;32m{user}\x1b[0m \x1b[1;34m{cwd}\x1b[0m \x1b[1;35m❯\x1b[0m ";
}

std::string home_dir() {
    const char* h = std::getenv("HOME");
    if (!h || !*h) h = std::getenv("USERPROFILE");
    return (h && *h) ? h : ".";
}
std::string data_dir() { return home_dir() + "/.moj-shell"; }
std::string plugins_dir() { return data_dir() + "/plugins"; }
std::string configs_dir() { return data_dir() + "/configs"; }
std::string cache_dir() { return data_dir() + "/cache"; }
std::string sdk_dir() { return data_dir() + "/sdk"; }

void ensure_dirs() {
    std::error_code ec;
    for (const auto& d : {data_dir(), plugins_dir(), configs_dir(), cache_dir(), sdk_dir()})
        fs::create_directories(d, ec);
}

bool valid_name(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; });
}

std::string quote_arg(const std::string& s) {
#ifdef _WIN32
    return "\"" + s + "\"";
#else
    std::string r = "'";
    for (char c : s) {
        if (c == '\'') r += "'\\''";
        else r += c;
    }
    return r + "'";
#endif
}

int shell_exec(const std::string& cmd) {
    std::cout.flush();
#ifdef _WIN32
    std::string wrapped = "\"" + cmd + "\"";  // cmd /c zdejmuje zewnętrzne cudzysłowy
    return std::system(wrapped.c_str());
#else
    int rc = std::system(cmd.c_str());
    if (rc == -1) return -1;
    if (WIFEXITED(rc)) return WEXITSTATUS(rc);
    if (WIFSIGNALED(rc)) return 128 + WTERMSIG(rc);
    return rc;
#endif
}

bool is_builtin_command(const std::string& n) {
    return n == "cd" || n == "exit" || n == "quit" || n == "help" || n == "plg";
}

const std::vector<BuiltinPlugin>& builtin_plugins() {
    static const std::vector<BuiltinPlugin> v = {
        {"visual_build", "1.0.0", "moj-shell",
         "Kreator budowania projektów (CMake/Make/g++) – demonstracja całego SDK", kEmbeddedVisualBuild},
    };
    return v;
}

// ---- konfiguracja pluginów: ~/.moj-shell/configs/<plugin>.cfg ---------------
namespace {

std::string cfg_path(const std::string& plugin) {
    std::string safe;
    for (char c : plugin) safe += (std::isalnum((unsigned char)c) || c == '_' || c == '-') ? c : '_';
    if (safe.empty()) safe = "_";
    return configs_dir() + "/" + safe + ".cfg";
}

std::string esc(const std::string& v) {
    std::string r;
    for (char c : v) {
        if (c == '\\') r += "\\\\";
        else if (c == '\n') r += "\\n";
        else if (c == '\r') continue;
        else r += c;
    }
    return r;
}
std::string unesc(const std::string& v) {
    std::string r;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == '\\' && i + 1 < v.size()) {
            ++i;
            r += (v[i] == 'n') ? '\n' : v[i];
        } else {
            r += v[i];
        }
    }
    return r;
}

std::map<std::string, std::string> cfg_read(const std::string& path) {
    std::map<std::string, std::string> m;
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        m[line.substr(0, eq)] = unesc(line.substr(eq + 1));
    }
    return m;
}

void cfg_write(const std::string& path, const std::map<std::string, std::string>& m) {
    std::error_code ec;
    fs::create_directories(configs_dir(), ec);
    std::ofstream f(path, std::ios::trunc);
    for (const auto& kv : m) f << kv.first << "=" << esc(kv.second) << "\n";
}

std::string sanitize_key(std::string k) {
    for (char& c : k)
        if (c == '=' || c == '\n' || c == '\r') c = '_';
    return k;
}

}  // namespace

// ---- sprzątanie po pluginie (PRZED dlclose – std::function ma kod w .so) ----
void remove_owner(const std::string& owner) {
    auto& st = state();
    for (auto it = st.commands.begin(); it != st.commands.end();) {
        if (it->second.owner == owner) it = st.commands.erase(it);
        else ++it;
    }
    st.shortcuts.erase(std::remove_if(st.shortcuts.begin(), st.shortcuts.end(),
                                      [&](const Shortcut& s) { return s.owner == owner; }),
                       st.shortcuts.end());
    st.hooks.erase(std::remove_if(st.hooks.begin(), st.hooks.end(), [&](const Hook& h) { return h.owner == owner; }),
                   st.hooks.end());
    if (st.prompt_owner == owner) {
        st.prompt = default_prompt();
        st.prompt_owner.clear();
    }
}

// ---- kontekst przekazywany do pluginu --------------------------------------
std::unique_ptr<TerminalContext> make_context(const std::string& plugin_name) {
    auto ctx = std::make_unique<TerminalContext>();
    ctx->plugin_name = plugin_name;
    const std::string owner = plugin_name;

    ctx->register_command = [owner](const std::string& name, const std::vector<std::string>& flags,
                                    CommandCallback cb, bool overwrite) -> bool {
        if (name.empty() || name.find_first_of(" \t\n") != std::string::npos || !cb) {
            std::cerr << "[" << owner << "] niepoprawna rejestracja komendy: '" << name << "'\n";
            return false;
        }
        if (is_builtin_command(name)) {
            std::cerr << "[" << owner << "] komenda '" << name << "' jest wbudowana i nie można jej nadpisać\n";
            return false;
        }
        auto& cmds = state().commands;
        auto it = cmds.find(name);
        if (it != cmds.end() && !overwrite) {
            std::cerr << "[" << owner << "] komenda '" << name << "' już istnieje (plugin: " << it->second.owner
                      << "); użyj overwrite=true\n";
            return false;
        }
        cmds[name] = Command{name, flags, std::move(cb), owner};
        return true;
    };

    ctx->register_shortcut = [owner](const std::string& combo, ShortcutCallback cb) -> bool {
        int key = tui::parse_combo(combo);
        if (key < 0 || !cb) {
            std::cerr << "[" << owner << "] niepoprawny lub zarezerwowany skrót: '" << combo << "'\n";
            return false;
        }
        auto& sc = state().shortcuts;
        sc.erase(std::remove_if(sc.begin(), sc.end(), [&](const Shortcut& s) { return s.key == key; }), sc.end());
        sc.push_back(Shortcut{key, combo, std::move(cb), owner});
        return true;
    };

    ctx->show_checkbox_modal = [](const std::string& title, const std::vector<std::string>& options) {
        return tui::checkbox_modal(title, options);
    };
    ctx->show_confirm_modal = [](const std::string& title, const std::string& q) {
        return tui::confirm_modal(title, q);
    };
    ctx->ask_input = [](const std::string& prompt) { return tui::input_modal(prompt); };

    ctx->save_config = [](const std::string& plugin, const std::string& key, const std::string& value) {
        auto path = cfg_path(plugin);
        auto m = cfg_read(path);
        m[sanitize_key(key)] = value;
        cfg_write(path, m);
    };
    ctx->load_config = [](const std::string& plugin, const std::string& key, const std::string& def) {
        auto m = cfg_read(cfg_path(plugin));
        auto it = m.find(sanitize_key(key));
        return it == m.end() ? def : it->second;
    };
    ctx->delete_config = [](const std::string& plugin) {
        std::error_code ec;
        fs::remove(cfg_path(plugin), ec);
    };

    ctx->set_prompt = [owner](const std::string& p) {
        state().prompt = p;
        state().prompt_owner = owner;
    };
    ctx->inject_input = [](const std::string& t) { state().pending_input += t; };
    ctx->on_before_command = [owner](BeforeCommandHook h) {
        if (h) state().hooks.push_back(Hook{owner, std::move(h)});
    };
    ctx->run_command = [](const std::string& cmd) { return shell_exec(cmd); };
    ctx->print = [](const std::string& t) { std::cout << t << std::endl; };
    return ctx;
}

}  // namespace host

// ============================================================================
//  plugins:: – kompilacja, ładowanie, hot-reload
// ============================================================================
namespace plugins {
namespace {

using LoadFn = void (*)(TerminalContext*);
using ConfigureFn = void (*)(TerminalContext*);
using RemoveFn = bool (*)(TerminalContext*);

#if defined(_WIN32)
const char* const LIB_EXT = ".dll";
#elif defined(__APPLE__)
const char* const LIB_EXT = ".dylib";
#else
const char* const LIB_EXT = ".so";
#endif

struct Loaded {
    void* handle = nullptr;
    LoadFn on_load = nullptr;
    ConfigureFn on_configure = nullptr;
    RemoveFn on_remove = nullptr;
    std::unique_ptr<TerminalContext> ctx;
    fs::file_time_type mtime{};
};

std::map<std::string, Loaded> g_loaded;
std::map<std::string, fs::file_time_type> g_failed;  // mtime źródła, dla którego kompilacja zawiodła

std::string cpp_path(const std::string& n) { return host::plugins_dir() + "/" + n + ".cpp"; }
std::string lib_path(const std::string& n) { return host::plugins_dir() + "/" + n + LIB_EXT; }

// ---- warstwa przenośności dla bibliotek dynamicznych -----------------------
void* lib_open(const std::string& p) {
#ifdef _WIN32
    return (void*)LoadLibraryA(p.c_str());
#else
    return dlopen(p.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}
void* lib_sym(void* h, const char* name) {
#ifdef _WIN32
    return (void*)GetProcAddress((HMODULE)h, name);
#else
    return dlsym(h, name);
#endif
}
void lib_close(void* h) {
#ifdef _WIN32
    FreeLibrary((HMODULE)h);
#else
    dlclose(h);
#endif
}
std::string lib_error() {
#ifdef _WIN32
    return "kod błędu " + std::to_string(GetLastError());
#else
    const char* e = dlerror();
    return e ? e : "nieznany błąd";
#endif
}

fs::file_time_type mtime_of(const std::string& p) {
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    return ec ? fs::file_time_type{} : t;
}

// ---- kompilacja do pliku tymczasowego <lib>.new ----------------------------
bool build_to_tmp(const std::string& name) {
    const char* env = std::getenv("MOJ_CXX");
    std::string cxx = (env && *env) ? env : "g++";
    std::string tmp = lib_path(name) + ".new";
    std::string log = host::cache_dir() + "/build_" + name + ".log";

    std::string cmd = cxx + " -std=c++20 -shared -fPIC -O2";
#if !defined(_WIN32) && !defined(__APPLE__)
    if (cxx.find("clang") == std::string::npos) cmd += " -fno-gnu-unique";  // pozwala poprawnie dlclose()
#endif
    cmd += " -I" + host::quote_arg(host::sdk_dir()) + " " + host::quote_arg(cpp_path(name)) + " -o " +
           host::quote_arg(tmp) + " 2> " + host::quote_arg(log);

    std::cout << "⚙  Kompilacja pluginu '" << name << "'..." << std::endl;
    int rc = host::shell_exec(cmd);
    std::error_code ec;
    if (rc != 0 || !fs::exists(tmp, ec)) {
        std::cerr << "✗ Błąd kompilacji pluginu '" << name << "' (kompilator: " << cxx << ")\n";
        std::ifstream f(log);
        std::stringstream ss;
        ss << f.rdbuf();
        std::string out = ss.str();
        if (out.size() > 4000) out = out.substr(0, 4000) + "\n[...]\n";
        std::cerr << out;
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

void promote(const std::string& name) {
    std::error_code ec;
    fs::remove(lib_path(name), ec);
    fs::rename(lib_path(name) + ".new", lib_path(name), ec);
}

bool load(const std::string& name, bool quiet = false) {
    if (g_loaded.count(name)) return true;
    std::string lib = lib_path(name);
    void* h = lib_open(lib);
    if (!h) {
        std::cerr << "✗ Nie można załadować " << lib << ": " << lib_error() << "\n";
        return false;
    }
    auto on_load = reinterpret_cast<LoadFn>(lib_sym(h, "on_plugin_load"));
    if (!on_load) {
        std::cerr << "✗ Plugin '" << name << "' nie eksportuje wymaganej funkcji on_plugin_load(TerminalContext*)\n";
        lib_close(h);
        return false;
    }
    Loaded L;
    L.handle = h;
    L.on_load = on_load;
    L.on_configure = reinterpret_cast<ConfigureFn>(lib_sym(h, "on_configure"));  // opcjonalne
    L.on_remove = reinterpret_cast<RemoveFn>(lib_sym(h, "on_remove"));            // opcjonalne
    L.ctx = host::make_context(name);
    L.mtime = mtime_of(cpp_path(name));
    TerminalContext* ctx = L.ctx.get();
    g_loaded.emplace(name, std::move(L));

    try {
        on_load(ctx);
    } catch (const std::exception& e) {
        std::cerr << "✗ Wyjątek w on_plugin_load('" << name << "'): " << e.what() << "\n";
        unload(name);
        return false;
    } catch (...) {
        std::cerr << "✗ Nieznany wyjątek w on_plugin_load('" << name << "')\n";
        unload(name);
        return false;
    }
    if (!quiet) std::cout << "✓ Załadowano plugin: " << name << std::endl;
    return true;
}

bool rebuild_and_load(const std::string& name) {
    if (!build_to_tmp(name)) return false;  // stara wersja (jeśli była) zostaje nietknięta
    unload(name);
    promote(name);
    return load(name);
}

}  // namespace

bool unload(const std::string& name) {
    auto it = g_loaded.find(name);
    if (it == g_loaded.end()) return false;
    host::remove_owner(name);  // najpierw zwolnij std::function z kodem z .so
    void* h = it->second.handle;
    g_loaded.erase(it);        // zniszczenie kontekstu
    lib_close(h);
    return true;
}

bool install(const std::string& name) {
    if (!host::valid_name(name)) return false;
    bool ok = rebuild_and_load(name);
    if (!ok) g_failed[name] = mtime_of(cpp_path(name));
    return ok;
}

bool reload(const std::string& name) {
    if (!is_installed(name)) return false;
    return rebuild_and_load(name);
}

bool is_installed(const std::string& name) {
    std::error_code ec;
    return host::valid_name(name) && fs::exists(cpp_path(name), ec);
}
bool is_loaded(const std::string& name) { return g_loaded.count(name) > 0; }
bool has_configure(const std::string& name) {
    auto it = g_loaded.find(name);
    return it != g_loaded.end() && it->second.on_configure;
}
bool has_remove(const std::string& name) {
    auto it = g_loaded.find(name);
    return it != g_loaded.end() && it->second.on_remove;
}

bool run_configure(const std::string& name) {
    auto it = g_loaded.find(name);
    if (it == g_loaded.end() || !it->second.on_configure) return false;
    try {
        it->second.on_configure(it->second.ctx.get());
    } catch (const std::exception& e) {
        std::cerr << "✗ Wyjątek w on_configure: " << e.what() << "\n";
    } catch (...) {
        std::cerr << "✗ Nieznany wyjątek w on_configure\n";
    }
    return true;
}

void purge_files(const std::string& name) {
    std::error_code ec;
    fs::remove(cpp_path(name), ec);
    fs::remove(lib_path(name), ec);
    fs::remove(lib_path(name) + ".new", ec);
    g_failed.erase(name);
}

bool remove(const std::string& name) {
    if (!is_installed(name)) {
        std::cerr << "Plugin '" << name << "' nie jest zainstalowany.\n";
        return false;
    }
    auto it = g_loaded.find(name);
    if (it != g_loaded.end() && it->second.on_remove) {
        bool allow = true;
        try {
            allow = it->second.on_remove(it->second.ctx.get());
        } catch (const std::exception& e) {
            std::cerr << "⚠ Wyjątek w on_remove (" << e.what() << ") – kontynuuję usuwanie.\n";
        } catch (...) {
            std::cerr << "⚠ Nieznany wyjątek w on_remove – kontynuuję usuwanie.\n";
        }
        if (!allow) {
            std::cout << "Odinstalowanie anulowane przez plugin." << std::endl;
            return false;
        }
    }
    unload(name);
    purge_files(name);
    std::cout << "✓ Usunięto plugin: " << name << std::endl;
    return true;
}

std::vector<std::string> installed_names() {
    std::set<std::string> s;
    std::error_code ec;
    for (fs::directory_iterator it(host::plugins_dir(), ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".cpp" && host::valid_name(it->path().stem().string()))
            s.insert(it->path().stem().string());
    }
    return {s.begin(), s.end()};
}

std::vector<std::string> loaded_names() {
    std::vector<std::string> v;
    for (auto& kv : g_loaded) v.push_back(kv.first);
    return v;
}

// ---- skan katalogu: ładowanie nowych plików + hot-reload zmienionych --------
void scan(bool startup) {
    std::set<std::string> present;
    for (const auto& name : installed_names()) {
        present.insert(name);
        auto mt = mtime_of(cpp_path(name));
        auto it = g_loaded.find(name);
        if (it != g_loaded.end()) {
            if (it->second.mtime != mt) {
                std::cout << "↻ Hot-reload: " << name << std::endl;
                if (!reload(name)) {
                    std::cerr << "  (zostaje poprzednia wersja pluginu)\n";
                    auto again = g_loaded.find(name);
                    if (again != g_loaded.end()) again->second.mtime = mt;  // nie ponawiaj do następnej edycji
                }
            }
            continue;
        }
        auto f = g_failed.find(name);
        if (f != g_failed.end() && f->second == mt) continue;  // ten sam zepsuty plik – nie kompiluj w kółko

        std::error_code ec;
        bool need_build = !fs::exists(lib_path(name), ec) || mtime_of(lib_path(name)) < mt;
        bool ok = need_build ? rebuild_and_load(name) : load(name, startup);
        if (!ok) g_failed[name] = mt;
        else g_failed.erase(name);
    }
    // plik .cpp zniknął z dysku -> wyładuj
    for (const auto& name : loaded_names()) {
        if (!present.count(name)) {
            std::cout << "✗ Usunięto źródło pluginu '" << name << "' – wyładowuję." << std::endl;
            unload(name);
        }
    }
}

// ---- inicjalizacja -----------------------------------------------------------
namespace {
void write_if_different(const std::string& path, const std::string& content) {
    {
        std::ifstream in(path, std::ios::binary);
        if (in) {
            std::stringstream ss;
            ss << in.rdbuf();
            if (ss.str() == content) return;
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
}
}  // namespace

void init() {
    host::ensure_dirs();
    write_if_different(host::sdk_dir() + "/terminal_sdk.hpp", kEmbeddedSdkHeader);

    // Jednorazowe zasianie wbudowanych (preinstalled) pluginów – po `plg rm` nie wracają same.
    const std::string marker = host::data_dir() + "/.seeded_v1";
    std::error_code ec;
    if (!fs::exists(marker, ec)) {
        for (const auto& b : host::builtin_plugins()) {
            if (!fs::exists(cpp_path(b.name), ec)) write_if_different(cpp_path(b.name), b.source);
        }
        std::ofstream(marker) << "1\n";
    }

    scan(true);
    auto names = loaded_names();
    if (!names.empty()) {
        std::cout << "Pluginy: ";
        for (size_t i = 0; i < names.size(); ++i) std::cout << (i ? ", " : "") << names[i];
        std::cout << std::endl;
    }
}

}  // namespace plugins
