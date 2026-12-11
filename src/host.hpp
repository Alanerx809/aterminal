// Wewnętrzny nagłówek hosta (współdzielony przez main / tui / plugin_manager / plg_cli).
#pragma once

#include "../sdk/terminal_sdk.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

// ----------------------------------------------------------------------------
namespace host {

struct Command {
    std::string name;
    std::vector<std::string> flags;
    CommandCallback fn;
    std::string owner;
};
struct Shortcut {
    int key = 0;
    std::string label;
    ShortcutCallback fn;
    std::string owner;
};
struct Hook {
    std::string owner;
    BeforeCommandHook fn;
};

struct State {
    std::map<std::string, Command> commands;
    std::vector<Shortcut> shortcuts;
    std::vector<Hook> hooks;
    std::string prompt;
    std::string prompt_owner;
    std::string pending_input;
    bool running = true;
    int exit_code = 0;
};
State& state();

std::string default_prompt();
std::string home_dir();
std::string data_dir();     // ~/.moj-shell
std::string plugins_dir();  // ~/.moj-shell/plugins
std::string configs_dir();  // ~/.moj-shell/configs
std::string cache_dir();    // ~/.moj-shell/cache
std::string sdk_dir();      // ~/.moj-shell/sdk
void ensure_dirs();

bool valid_name(const std::string& s);  // [A-Za-z0-9_-]{1,64}
std::string quote_arg(const std::string& s);
int shell_exec(const std::string& cmd);
bool is_builtin_command(const std::string& name);
void remove_owner(const std::string& owner);  // usuwa komendy/skróty/hooki pluginu
std::unique_ptr<TerminalContext> make_context(const std::string& plugin_name);
std::vector<std::string> split_args(const std::string& line);

struct BuiltinPlugin {
    const char* name;
    const char* version;
    const char* author;
    const char* description;
    const char* source;  // pełny kod .cpp wbudowany w binarkę
};
const std::vector<BuiltinPlugin>& builtin_plugins();

}  // namespace host

// ----------------------------------------------------------------------------
namespace plugins {
void init();                                // sdk, seed wbudowanych, ładowanie wszystkich
void scan(bool startup = false);            // skan katalogu + hot-reload
bool install(const std::string& name);      // kompiluje i ładuje (plik .cpp musi już leżeć w plugins/)
bool reload(const std::string& name);
bool unload(const std::string& name);
bool remove(const std::string& name);       // pełny przepływ on_remove -> unload -> kasowanie plików
void purge_files(const std::string& name);  // kasuje .cpp/.so bez pytania
bool is_installed(const std::string& name);
bool is_loaded(const std::string& name);
bool has_configure(const std::string& name);
bool has_remove(const std::string& name);
bool run_configure(const std::string& name);
std::vector<std::string> installed_names();
std::vector<std::string> loaded_names();
}  // namespace plugins

// ----------------------------------------------------------------------------
namespace plg {
int run(const std::vector<std::string>& args);
std::vector<std::string> available_names();  // z lokalnej kopii index.json + wbudowane (dla IntelliSense)
}  // namespace plg

// ----------------------------------------------------------------------------
namespace tui {

constexpr int K_EOF = -1;
constexpr int K_NONE = 0;
constexpr int K_TAB = 9;
constexpr int K_ENTER = 13;
constexpr int K_ESC = 27;
constexpr int K_BACKSPACE = 127;
constexpr int K_UP = 1001, K_DOWN = 1002, K_RIGHT = 1003, K_LEFT = 1004;
constexpr int K_HOME = 1005, K_END = 1006, K_DEL = 1007, K_PGUP = 1008, K_PGDN = 1009;
constexpr int K_F1 = 1101;  // F1..F12 = K_F1 .. K_F1 + 11
constexpr int K_ALT = 2000;  // Alt+<znak> = K_ALT + znak

void init_console();   // Windows: UTF-8 + sekwencje VT
bool interactive();    // czy stdin i stdout to terminal
void write(const std::string& s);
void terminal_size(int& rows, int& cols);

class RawMode {  // RAII – zagnieżdżalny tryb surowy terminala
public:
    RawMode();
    ~RawMode();
    RawMode(const RawMode&) = delete;
    RawMode& operator=(const RawMode&) = delete;

private:
    bool active_ = false;
};

int read_key();  // zwraca znak/bajt, kod K_* lub K_EOF
int parse_combo(const std::string& combo);  // "Ctrl+B" -> kod, -1 gdy niepoprawny/zarezerwowany

size_t utf8_len(const std::string& s);
size_t visible_width(const std::string& s);  // pomija sekwencje ANSI
std::string utf8_slice(const std::string& s, size_t from_cp, size_t count_cp);

std::vector<std::string> checkbox_modal(const std::string& title, const std::vector<std::string>& options);
bool confirm_modal(const std::string& title, const std::string& question);
std::string input_modal(const std::string& prompt, bool* ok = nullptr);

}  // namespace tui
