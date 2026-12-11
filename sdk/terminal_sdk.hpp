// ============================================================================
//  moj-shell – SDK dla twórców pluginów  (samodzielny plik nagłówkowy)
// ============================================================================
//  Plugin to pojedynczy plik .cpp, który moj-shell kompiluje w locie do .so/.dll:
//      g++ -std=c++20 -shared -fPIC plugin.cpp -o plugin.so
//
//  Wymagane / opcjonalne funkcje (extern "C"):
//      MOJ_PLUGIN_EXPORT void on_plugin_load(TerminalContext* ctx);   // wymagana
//      MOJ_PLUGIN_EXPORT void on_configure  (TerminalContext* ctx);   // opcjonalna
//      MOJ_PLUGIN_EXPORT bool on_remove     (TerminalContext* ctx);   // opcjonalna
//
//  Uwaga: wskaźnik `ctx` jest ważny aż do wyładowania pluginu – można go
//  zapamiętać w zmiennej statycznej. Plugin musi być kompilowany tym samym
//  kompilatorem / biblioteką standardową co host (domyślnie: g++).
// ============================================================================
#pragma once

#include <functional>
#include <string>
#include <vector>

#define MOJ_SDK_VERSION 1

#if defined(_WIN32)
#define MOJ_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
#define MOJ_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

// Callback komendy: args = argumenty BEZ nazwy komendy.
using CommandCallback = std::function<void(const std::vector<std::string>& args)>;
// Callback skrótu klawiszowego.
using ShortcutCallback = std::function<void()>;
// Hook (preprocesor): dostaje wpisaną linię, zwraca linię do wykonania.
// Zwrócenie pustego stringa ANULUJE wykonanie komendy.
using BeforeCommandHook = std::function<std::string(const std::string& line)>;

struct TerminalContext {
    int sdk_version = MOJ_SDK_VERSION;
    std::string plugin_name;  // nazwa tego pluginu (nazwa pliku bez .cpp)

    // Rejestruje komendę. `flags` zasilają IntelliSense (np. {"-l","-f"}).
    // Jeśli komenda już istnieje: nadpisuje ją tylko gdy overwrite == true.
    // Zwraca false, gdy rejestracja się nie powiodła (np. nazwa zarezerwowana: cd, exit, help, plg).
    std::function<bool(const std::string& name, const std::vector<std::string>& flags,
                       CommandCallback callback, bool overwrite)>
        register_command;

    // Rejestruje globalny skrót: "Ctrl+B", "Alt+X", "F5" ... (Ctrl+C/D/H/I/M zarezerwowane).
    // Alt+<litera> działa tylko w terminalach POSIX.
    std::function<bool(const std::string& key_combo, ShortcutCallback callback)> register_shortcut;

    // Okienko modalne z wielokrotnym wyborem [x]. Zwraca zaznaczone opcje
    // (w kolejności z `options`); Esc anuluje i zwraca pustą listę.
    std::function<std::vector<std::string>(const std::string& title,
                                           const std::vector<std::string>& options)>
        show_checkbox_modal;

    // Okienko Tak/Nie (domyślnie zaznaczone "Nie"). Esc = false.
    std::function<bool(const std::string& title, const std::string& question)> show_confirm_modal;

    // Pobiera tekst od użytkownika (okienko z polem tekstowym). Esc zwraca "".
    std::function<std::string(const std::string& prompt)> ask_input;

    // Ustawienia w ~/.moj-shell/configs/<plugin>.cfg
    std::function<void(const std::string& plugin_name, const std::string& key, const std::string& value)> save_config;
    std::function<std::string(const std::string& plugin_name, const std::string& key,
                              const std::string& default_val)>
        load_config;
    std::function<void(const std::string& plugin_name)> delete_config;  // usuwa cały plik .cfg

    // Prompt (obsługuje kody ANSI oraz symbole {cwd} i {user}).
    // Po wyładowaniu pluginu host przywraca domyślny prompt.
    std::function<void(const std::string& new_prompt)> set_prompt;

    // Wstrzykuje tekst do bufora wpisywania (w skrócie: w miejsce kursora,
    // w komendzie: jako wstępna zawartość następnego promptu).
    std::function<void(const std::string& text)> inject_input;

    // Rejestruje hook uruchamiany przed każdą komendą.
    std::function<void(BeforeCommandHook hook)> on_before_command;

    // Uruchamia prawdziwy proces/komendę powłoki systemowej. Zwraca kod wyjścia.
    std::function<int(const std::string& cmd)> run_command;

    // Wypisuje linię tekstu na terminalu (UTF-8).
    std::function<void(const std::string& text)> print;
};
