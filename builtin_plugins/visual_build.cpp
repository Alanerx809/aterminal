// visual_build – wbudowany plugin demonstrujący CAŁE SDK moj-shell:
//   register_command (z overwrite) · register_shortcut · show_checkbox_modal · show_confirm_modal ·
//   ask_input · save_config / load_config / delete_config · set_prompt · inject_input ·
//   on_before_command · run_command · on_configure · on_remove
//
// Komenda:   build [-r|--release] [-d|--debug] [-c|--clean] [-jN]
// Alias:     "bb ..."  ->  "build ..."   (hook on_before_command)
// Skróty:    Ctrl+B – wybierz flagi w okienku i wstrzyknij gotową komendę do linii
//            F5     – powtórz ostatni build
#include "terminal_sdk.hpp"

#include <cctype>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static const char* const PLUGIN = "visual_build";
static TerminalContext* g_ctx = nullptr;

static std::string cfg(const std::string& key, const std::string& def) {
    return g_ctx->load_config(PLUGIN, key, def);
}

static void apply_prompt() {
    if (cfg("prompt_tag", "1") != "1") return;
    std::string type = cfg("release", "1") == "1" ? "Release" : "Debug";
    g_ctx->set_prompt("\x1b[1;32m{user}\x1b[0m \x1b[1;34m{cwd}\x1b[0m \x1b[33m[build:" + type +
                      "]\x1b[0m \x1b[1;35m\xE2\x9D\xAF\x1b[0m ");
}

// Wykrywa typ projektu i składa komendę budowania.
static std::string build_command(const std::vector<std::string>& args) {
    bool release = cfg("release", "1") == "1";
    bool clean = cfg("clean", "0") == "1";
    bool ninja = cfg("ninja", "0") == "1";
    std::string jobs = cfg("jobs", "4");
    for (const auto& a : args) {
        if (a == "-r" || a == "--release") release = true;
        else if (a == "-d" || a == "--debug") release = false;
        else if (a == "-c" || a == "--clean") clean = true;
        else if (a.size() > 2 && a.compare(0, 2, "-j") == 0) jobs = a.substr(2);
    }
    const std::string type = release ? "Release" : "Debug";

    if (fs::exists("CMakeLists.txt")) {
        std::string cmd;
        if (clean) cmd += "cmake -E remove_directory build && ";
        cmd += "cmake -S . -B build -DCMAKE_BUILD_TYPE=" + type + (ninja ? " -G Ninja" : "") +
               " && cmake --build build -j " + jobs;
        return cmd;
    }
    if (fs::exists("Makefile")) {
        return std::string(clean ? "make clean && " : "") + "make -j" + jobs + (release ? "" : " DEBUG=1");
    }
    std::string files;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(".", ec))
        if (e.path().extension() == ".cpp") files += " \"" + e.path().filename().string() + "\"";
    if (!files.empty())
        return std::string("g++ -std=c++20 ") + (release ? "-O2" : "-g -O0") + " -Wall" + files + " -o a.out";
    return "";
}

static void do_build(const std::vector<std::string>& args) {
    std::string cmd = build_command(args);
    if (cmd.empty()) {
        g_ctx->print("build: nie wykryto projektu (CMakeLists.txt / Makefile / pliki .cpp) w tym katalogu.");
        return;
    }
    g_ctx->print("\xE2\x96\xB6 " + cmd);
    g_ctx->save_config(PLUGIN, "last_cmd", cmd);
    int rc = g_ctx->run_command(cmd);
    g_ctx->print(rc == 0 ? "\xE2\x9C\x93 Build zakończony pomyślnie." : "\xE2\x9C\x97 Build nieudany (kod " + std::to_string(rc) + ").");
}

// ---------------------------------------------------------------------------
MOJ_PLUGIN_EXPORT void on_plugin_load(TerminalContext* ctx) {
    g_ctx = ctx;

    // 1) Komenda – overwrite=true: nadpisze ewentualną inną komendę "build".
    ctx->register_command("build", {"-r", "-d", "-c", "-j4", "-j8", "--release", "--debug", "--clean"}, do_build, true);

    // 2) Skróty klawiszowe
    ctx->register_shortcut("Ctrl+B", [] {
        auto picked = g_ctx->show_checkbox_modal("Szybki build – wybierz flagi",
                                                 {"-r  Release", "-d  Debug", "-c  Czyść katalog build"});
        std::string line = "build";
        for (const auto& p : picked) line += " " + p.substr(0, 2);
        g_ctx->inject_input(line);  // trafia do bufora – możesz jeszcze edytować i zatwierdzić Enterem
    });
    ctx->register_shortcut("F5", [] {
        std::string last = cfg("last_cmd", "");
        if (last.empty()) {
            g_ctx->print("F5: brak poprzedniego buildu (uruchom najpierw 'build').");
            return;
        }
        g_ctx->print("\xE2\x86\xBB " + last);
        g_ctx->run_command(last);
    });

    // 3) Hook preprocesora – alias "bb" -> "build"
    ctx->on_before_command([](const std::string& line) -> std::string {
        if (line == "bb" || line.compare(0, 3, "bb ") == 0) return "build" + line.substr(2);
        return line;
    });

    // 4) Prompt z tagiem trybu budowania
    apply_prompt();
}

// Opcjonalny kreator – po `plg install` oraz pod `plg config visual_build`.
MOJ_PLUGIN_EXPORT void on_configure(TerminalContext* ctx) {
    g_ctx = ctx;
    auto sel = ctx->show_checkbox_modal(
        "visual_build – ustawienia",
        {"Tryb Release domyślnie", "Czyść katalog build przed budową", "Użyj generatora Ninja", "Pokazuj tryb w prompcie"});
    auto has = [&](const std::string& s) {
        for (const auto& x : sel)
            if (x == s) return true;
        return false;
    };
    std::string jobs = ctx->ask_input("Liczba wątków kompilacji (-j), puste = 4:");
    bool digits = !jobs.empty();
    for (char c : jobs) digits = digits && std::isdigit((unsigned char)c);
    if (!digits) jobs = "4";

    ctx->save_config(PLUGIN, "release", has("Tryb Release domyślnie") ? "1" : "0");
    ctx->save_config(PLUGIN, "clean", has("Czyść katalog build przed budową") ? "1" : "0");
    ctx->save_config(PLUGIN, "ninja", has("Użyj generatora Ninja") ? "1" : "0");
    ctx->save_config(PLUGIN, "prompt_tag", has("Pokazuj tryb w prompcie") ? "1" : "0");
    ctx->save_config(PLUGIN, "jobs", jobs);
    apply_prompt();
    ctx->print("visual_build: ustawienia zapisane (-j" + jobs + ").");
}

// Opcjonalne – zwróć false, aby anulować odinstalowanie.
MOJ_PLUGIN_EXPORT bool on_remove(TerminalContext* ctx) {
    g_ctx = ctx;
    if (!ctx->show_confirm_modal("Odinstaluj visual_build", "Czy na pewno chcesz odinstalować ten plugin?")) return false;
    if (ctx->show_confirm_modal("Dane pluginu", "Usunąć też zapisane ustawienia (plik .cfg)?"))
        ctx->delete_config(PLUGIN);
    return true;  // host sam przywróci domyślny prompt i usunie komendy/skróty/hooki
}
