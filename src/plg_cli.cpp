// Menedżer paczek `plg`: rejestr na GitHubie (index.json), pobieranie przez curl,
// kompilacja i ładowanie pluginów na żywo.
#include "host.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <sstream>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace plg {
namespace {

// Zmień na własne repozytorium (albo ustaw zmienną MOJ_SHELL_REGISTRY / plik ~/.moj-shell/registry.url).
// Adres musi wskazywać katalog z index.json, np. https://raw.githubusercontent.com/<user>/<repo>/main/
constexpr const char* kDefaultRegistry = "https://raw.githubusercontent.com/Alanerx809/aterminal-plugins/main/";

struct Entry {
    std::string name, version = "?", author = "?", description, file;
    bool preinstalled = false;
    bool builtin = false;
    const char* builtin_src = nullptr;
};

std::vector<std::string> g_names_cache;
bool g_names_loaded = false;

// ---- rejestr -----------------------------------------------------------------
std::string registry_base() {
    std::string base;
    if (const char* e = std::getenv("MOJ_SHELL_REGISTRY"); e && *e) {
        base = e;
    } else {
        std::ifstream f(host::data_dir() + "/registry.url");
        std::getline(f, base);
        while (!base.empty() && (base.back() == '\r' || base.back() == ' ')) base.pop_back();
    }
    if (base.empty()) base = kDefaultRegistry;
    if (base.back() != '/') base += '/';
    return base;
}

bool safe_url(const std::string& u) {
    if (u.rfind("https://", 0) != 0 && u.rfind("http://", 0) != 0 && u.rfind("file://", 0) != 0) return false;
    return u.find_first_of(" \"'`$&|;<>\\\n\r") == std::string::npos;
}

bool safe_rel_path(const std::string& p) {
    if (p.empty() || p[0] == '/' || p.find("..") != std::string::npos) return false;
    return std::all_of(p.begin(), p.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == '/'; });
}

bool download(const std::string& url, const std::string& dest) {
    if (!safe_url(url)) {
        std::cerr << "✗ Niedozwolony adres URL: " << url << "\n";
        return false;
    }
#ifdef _WIN32
    const std::string quiet = " 2>nul";
#else
    const std::string quiet = " 2>/dev/null";
#endif
    std::string cmd = "curl -fsSL --connect-timeout 10 --max-time 60 -o " + host::quote_arg(dest) + " " +
                      host::quote_arg(url) + quiet;
    return host::shell_exec(cmd) == 0;
}

std::string index_cache() { return host::cache_dir() + "/index.json"; }

bool parse_index(const std::string& path, std::vector<Entry>& out, std::string& err) {
    std::ifstream f(path);
    if (!f) {
        err = "brak pliku";
        return false;
    }
    std::string txt((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    json j = json::parse(txt, nullptr, false);
    if (j.is_discarded()) {
        err = "niepoprawny JSON";
        return false;
    }
    const json* arr = &j;
    if (j.is_object() && j.contains("plugins")) arr = &j["plugins"];
    if (!arr->is_array()) {
        err = "oczekiwano tablicy paczek";
        return false;
    }
    for (const auto& it : *arr) {
        try {
            Entry e;
            e.name = it.value("name", std::string());
            if (!host::valid_name(e.name)) continue;
            e.version = it.value("version", std::string("?"));
            e.author = it.value("author", std::string("?"));
            e.description = it.value("description", std::string());
            e.file = it.value("file", "plugins/" + e.name + ".cpp");
            e.preinstalled = it.value("preinstalled", false);
            out.push_back(std::move(e));
        } catch (const std::exception&) {
            continue;  // pomiń uszkodzony wpis
        }
    }
    return true;
}

// Wbudowane (z kodu) + paczki z index.json. Wbudowane mają pierwszeństwo przy tej samej nazwie.
std::vector<Entry> load_entries(bool refresh) {
    std::vector<Entry> all;
    for (const auto& b : host::builtin_plugins()) {
        Entry e;
        e.name = b.name;
        e.version = b.version;
        e.author = b.author;
        e.description = b.description;
        e.preinstalled = true;
        e.builtin = true;
        e.builtin_src = b.source;
        all.push_back(std::move(e));
    }
    host::ensure_dirs();
    if (refresh) {
        std::string tmp = index_cache() + ".part";
        if (download(registry_base() + "index.json", tmp)) {
            std::error_code ec;
            fs::remove(index_cache(), ec);
            fs::rename(tmp, index_cache(), ec);
            g_names_loaded = false;
        } else {
            std::error_code ec;
            fs::remove(tmp, ec);
            std::cerr << "⚠ Nie udało się pobrać index.json z " << registry_base()
                      << (fs::exists(index_cache(), ec) ? " – używam lokalnej kopii.\n" : "\n");
        }
    }
    std::vector<Entry> remote;
    std::string err;
    std::error_code ec;
    if (fs::exists(index_cache(), ec) && !parse_index(index_cache(), remote, err))
        std::cerr << "⚠ index.json: " << err << "\n";
    for (auto& r : remote) {
        bool dup = std::any_of(all.begin(), all.end(), [&](const Entry& e) { return e.name == r.name; });
        if (!dup) all.push_back(std::move(r));
    }
    return all;
}

const Entry* find_entry(const std::vector<Entry>& v, const std::string& name) {
    for (const auto& e : v)
        if (e.name == name) return &e;
    return nullptr;
}

std::string pad(const std::string& s, size_t w) { return s.size() >= w ? s : s + std::string(w - s.size(), ' '); }

// ---- polecenia ------------------------------------------------------------------
int cmd_list() {
    auto entries = load_entries(true);
    std::cout << "\x1b[1mRejestr:\x1b[0m " << registry_base() << "\n\n";
    std::set<std::string> shown;
    for (const auto& e : entries) {
        shown.insert(e.name);
        bool inst = plugins::is_installed(e.name);
        std::string tag = inst ? "[ZAINSTALOWANY]" : "[DOSTĘPNY]";
        size_t pad_n = 16 - (inst ? 15 : 10);
        std::cout << (inst ? "\x1b[32m" : "\x1b[33m") << tag << "\x1b[0m" << std::string(pad_n, ' ') << "\x1b[1m"
                  << pad(e.name, 18) << "\x1b[0m" << pad("v" + e.version, 9)
                  << (e.preinstalled ? "\x1b[36m(wbudowany)\x1b[0m " : "") << "\x1b[90m" << e.description << "\x1b[0m\n";
    }
    for (const auto& n : plugins::installed_names()) {
        if (shown.count(n)) continue;
        std::cout << "\x1b[32m[ZAINSTALOWANY]\x1b[0m \x1b[1m" << pad(n, 18) << "\x1b[0m\x1b[90m(lokalny)\x1b[0m\n";
    }
    if (entries.empty()) std::cout << "(brak paczek)\n";
    return 0;
}

int do_install(const Entry& e) {
    if (plugins::is_installed(e.name)) {
        std::cout << "Plugin '" << e.name << "' jest już zainstalowany (plg config / plg reload / plg rm).\n";
        return 0;
    }
    host::ensure_dirs();
    fs::path src = fs::path(host::plugins_dir()) / (e.name + ".cpp");
    std::error_code ec;
    if (e.builtin) {
        std::ofstream(src, std::ios::binary | std::ios::trunc) << e.builtin_src;
    } else {
        if (!safe_rel_path(e.file)) {
            std::cerr << "✗ Niebezpieczna ścieżka pliku w index.json: '" << e.file << "'\n";
            return 1;
        }
        std::string part = src.string() + ".part";
        std::cout << "⬇  Pobieram " << e.file << "..." << std::endl;
        if (!download(registry_base() + e.file, part)) {
            fs::remove(part, ec);
            std::cerr << "✗ Pobieranie nie powiodło się.\n";
            return 1;
        }
        if (fs::file_size(part, ec) == 0) {
            fs::remove(part, ec);
            std::cerr << "✗ Pobrany plik jest pusty.\n";
            return 1;
        }
        fs::rename(part, src, ec);
    }

    if (!plugins::install(e.name)) {  // kompilacja + ładowanie na żywo (bez restartu)
        plugins::purge_files(e.name);
        std::cerr << "✗ Instalacja przerwana.\n";
        return 1;
    }
    std::cout << "✓ Zainstalowano: " << e.name << " v" << e.version << std::endl;
    if (plugins::has_configure(e.name)) {
        std::cout << "Uruchamiam konfigurator pluginu..." << std::endl;
        plugins::run_configure(e.name);
    }
    g_names_loaded = false;
    return 0;
}

int cmd_get(const std::string& name) {
    auto entries = load_entries(true);
    const Entry* e = find_entry(entries, name);
    if (!e) {
        std::cout << "Nie znaleziono paczki '" << name << "'. Zobacz: plg list\n";
        return 1;
    }
    bool inst = plugins::is_installed(name);
    std::cout << "\x1b[1m" << e->name << "\x1b[0m  v" << e->version << "\n"
              << "  Autor:   " << e->author << "\n"
              << "  Opis:    " << e->description << "\n"
              << "  Źródło:  " << (e->builtin ? std::string("wbudowany w moj-shell") : registry_base() + e->file) << "\n"
              << "  Status:  " << (inst ? "[ZAINSTALOWANY]" : "[DOSTĘPNY]") << (e->preinstalled ? "  (preinstalled)" : "")
              << "\n";
    if (inst) return 0;
    std::cout << "\x1b[33mUwaga: plugin to natywny kod C++ uruchamiany z Twoimi uprawnieniami. Instaluj tylko zaufane "
                 "paczki.\x1b[0m\n";
    std::cout << "Czy chcesz zainstalować ten plugin? [y/n]: " << std::flush;
    std::string ans;
    std::getline(std::cin, ans);
    if (!ans.empty() && (ans[0] == 'y' || ans[0] == 'Y')) return do_install(*e);
    std::cout << "Anulowano.\n";
    return 0;
}

int cmd_install(const std::string& name) {
    auto entries = load_entries(true);
    const Entry* e = find_entry(entries, name);
    if (!e) {
        std::cout << "Nie znaleziono paczki '" << name << "'. Zobacz: plg list\n";
        return 1;
    }
    return do_install(*e);
}

int cmd_config(const std::string& name) {
    if (!plugins::is_installed(name)) {
        std::cout << "Plugin '" << name << "' nie jest zainstalowany.\n";
        return 1;
    }
    if (!plugins::is_loaded(name)) {
        std::cout << "Plugin '" << name << "' nie jest załadowany (błąd kompilacji?). Spróbuj: plg reload " << name << "\n";
        return 1;
    }
    if (!plugins::has_configure(name)) {
        std::cout << "Plugin '" << name << "' nie ma konfiguratora (on_configure).\n";
        return 0;
    }
    plugins::run_configure(name);
    return 0;
}

int cmd_rm(const std::string& name) {
    bool ok = plugins::remove(name);
    g_names_loaded = false;
    return ok ? 0 : 1;
}

void usage() {
    std::cout << "plg – menedżer paczek moj-shell\n"
                 "  plg list               lista paczek (rejestr + wbudowane) i ich status\n"
                 "  plg get <nazwa>        szczegóły paczki i pytanie o instalację\n"
                 "  plg install <nazwa>    pobierz, skompiluj i załaduj na żywo\n"
                 "  plg config <nazwa>     uruchom konfigurator pluginu (on_configure)\n"
                 "  plg rm <nazwa>         odinstaluj (wywołuje on_remove, jeśli istnieje)\n"
                 "  plg reload <nazwa>     ponowna kompilacja i załadowanie pluginu\n"
                 "Rejestr: zmienna MOJ_SHELL_REGISTRY lub plik ~/.moj-shell/registry.url\n";
}

}  // namespace

std::vector<std::string> available_names() {
    if (!g_names_loaded) {
        std::set<std::string> s;
        for (const auto& b : host::builtin_plugins()) s.insert(b.name);
        std::vector<Entry> remote;
        std::string err;
        std::error_code ec;
        if (fs::exists(index_cache(), ec) && parse_index(index_cache(), remote, err))
            for (const auto& e : remote) s.insert(e.name);
        g_names_cache.assign(s.begin(), s.end());
        g_names_loaded = true;
    }
    return g_names_cache;
}

int run(const std::vector<std::string>& args) {
    if (args.empty() || args[0] == "help" || args[0] == "--help") {
        usage();
        return 0;
    }
    const std::string& sub = args[0];
    if (sub == "list") return cmd_list();

    if (sub == "get" || sub == "install" || sub == "config" || sub == "rm" || sub == "reload") {
        if (args.size() < 2) {
            std::cout << "Użycie: plg " << sub << " <nazwa>\n";
            return 1;
        }
        const std::string& name = args[1];
        if (!host::valid_name(name)) {
            std::cout << "Niepoprawna nazwa paczki (dozwolone: litery, cyfry, _ i -).\n";
            return 1;
        }
        if (sub == "get") return cmd_get(name);
        if (sub == "install") return cmd_install(name);
        if (sub == "config") return cmd_config(name);
        if (sub == "rm") return cmd_rm(name);
        if (!plugins::is_installed(name)) {
            std::cout << "Plugin '" << name << "' nie jest zainstalowany.\n";
            return 1;
        }
        return plugins::reload(name) ? 0 : 1;
    }
    std::cout << "Nieznana podkomenda: " << sub << "\n";
    usage();
    return 1;
}

}  // namespace plg
