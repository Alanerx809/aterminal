# ATerminal (`moj-shell`)

Lekki, modularny terminal i powłoka poleceń (smart shell) napisana w czystym **C++20**. Projekt łączy klasyczne uruchamianie procesów systemowych z natywnym systemem wtyczek kompilowanych w locie, interaktywnym interfejsem TUI (okienka modalne w terminalu), autouzupełnianiem na żywo oraz wbudowanym menedżerem paczek **`plg`**.

---

## Spis treści

1. [Główne możliwości](#główne-możliwości)
2. [Wymagania i kompilacja](#wymagania-i-kompilacja)
3. [Struktura katalogów i plików](#struktura-katalogów-i-plików)
4. [Wbudowane komendy i menedżer paczek `plg`](#wbudowane-komendy-i-menedżer-paczek-plg)
5. [Dokumentacja SDK — jak pisać własne pluginy w C++](#dokumentacja-sdk--jak-pisać-własne-pluginy-w-c)
   - [Szybki start (minimalny plugin)](#szybki-start-minimalny-plugin)
   - [Cykl życia pluginu](#cykl-życia-pluginu)
   - [Referencja API (`TerminalContext`)](#referencja-api-terminalcontext)
   - [Tworzenie interaktywnych okienek TUI](#tworzenie-interaktywnych-okienek-tui)
   - [Zapis i odczyt konfiguracji](#zapis-i-odczyt-konfiguracji)
   - [Przechwytywanie komend (Hooki) i skróty klawiszowe](#przechwytywanie-komend-hooki-i-skróty-klawiszowe)
6. [Publikowanie własnych wtyczek w rejestrze GitHub](#publikowanie-własnych-wtyczek-w-rejestrze-github)

---

## Główne możliwości

* **Natywny system pluginów w C++:** Wtyczki to zwykłe pliki źródłowe `.cpp`. Terminal automatycznie kompiluje je w tle do bibliotek współdzielonych (`.dll` na Windowsie / `.so` na Linuxie) i ładuje dynamicznie bez konieczności restartowania programu (*hot-reload*).
* **Dwukierunkowe SDK (`terminal_sdk.hpp`):** Pluginy nie tylko dodają własne komendy, ale mogą też nadpisywać istniejące polecenia, zmieniać prompt, wstrzykiwać tekst do linii poleceń, podpinać globalne skróty klawiszowe oraz modyfikować wpisany tekst przed jego wykonaniem.
* **Wbudowany menedżer paczek `plg`:** Pozwala przeglądać, pobierać, instalować, konfigurować i usuwać wtyczki bezpośrednio ze zdalnego rejestru na GitHubie (`index.json`).
* **Interaktywny silnik TUI:** Czysta obsługa sekwencji ANSI i alternatywnego bufora ekranu umożliwia rysowanie okienek modalnych z wielokrotnym wyborem (checkboxy) oraz pól tekstowych bez zewnętrznych zależności graficznych.
* **Autouzupełnianie (IntelliSense):** Podpowiadanie komend, flag oraz nazw paczek na żywo podczas pisania.
* **Pełna obsługa procesów systemowych:** Każde polecenie, które nie należy do wtyczek ani menedżera `plg`, jest przekazywane bezpośrednio do systemu operacyjnego.

---

## Wymagania i kompilacja

### Wymagania
* Kompilator wspierający **C++20** (`g++` 11+ / Clang 14+ / MSVC)
* **CMake** w wersji 3.16 lub nowszej
* **Git** oraz **`curl`** (wykorzystywane przez menedżer `plg` do komunikacji z rejestrem)
* Na Windowsie zalecane środowisko **MSYS2 UCRT64**

### Budowanie projektu (CMake)

```bash
# 1. Klonowanie repozytorium
git clone https://github.com/Alanerx809/ATerminal.git
cd ATerminal

# 2. Konfiguracja projektu (CMake automatycznie pobierze nlohmann/json i wygeneruje pliki SDK)
cmake -B build -G "MinGW Makefiles"

# 3. Kompilacja
cmake --build build
```

*(Na Linuxie lub z zainstalowanym generatorem Ninja można użyć `cmake -B build -G Ninja && cmake --build build`).*

Gotowy plik wykonywalny znajduje się w `build/moj-shell.exe` (lub `build/moj-shell` na Linuxie).

---

## Struktura katalogów i plików

### Struktura kodu źródłowego
```text
ATerminal/
├── CMakeLists.txt              # Konfiguracja budowania i generowanie zasobów wbudowanych
├── sdk/
│   └── terminal_sdk.hpp        # Jedyny plik nagłówkowy wymagany do pisania pluginów
├── src/
│   ├── host.hpp                # Wspólne deklaracje wewnętrzne rdzenia
│   ├── main.cpp                # Pętla główna REPL, obsługa klawiatury, skrótów i procesów
│   ├── tui_modals.cpp          # Silnik TUI (okienka modalne, checkboxy, kody ANSI)
│   ├── plugin_manager.cpp      # Kompilacja .cpp w locie, dlopen/LoadLibrary, zarządzanie pamięcią
│   └── plg_cli.cpp             # Obsługa komend menedżera paczek `plg` i cache'u
└── builtin_plugins/
    └── visual_build.cpp        # Przykładowy wbudowany plugin (kreator kompilacji)
```

### Katalog roboczy użytkownika (`~/.moj-shell/`)
Przy pierwszym uruchomieniu terminal tworzy w katalogu domowym użytkownika strukturę roboczą:
* `~/.moj-shell/sdk/terminal_sdk.hpp` – lokalna kopia pliku nagłówkowego SDK używana podczas kompilacji wtyczek.
* `~/.moj-shell/plugins/` – pliki źródłowe `.cpp` zainstalowanych pluginów.
* `~/.moj-shell/bin/` – skompilowane biblioteki `.dll` / `.so`.
* `~/.moj-shell/configs/` – pliki ustawień poszczególnych wtyczek (`<nazwa>.cfg`).
* `~/.moj-shell/cache/` – lokalna kopia pliku `index.json` z rejestru.

---

## Wbudowane komendy i menedżer paczek `plg`

### Podstawowe polecenia powłoki
* `cd <ścieżka>` – zmiana bieżącego katalogu roboczego (brak argumentu przenosi do katalogu domowego).
* `exit` – bezpieczne wyładowanie wszystkich pluginów i zamknięcie terminala.
* *Dowolna inna komenda* – uruchamiana jako natywny proces systemowy (np. `git status`, `g++`, `ls`, `dir`).

### Menedżer paczek `plg`

| Komenda | Opis działania |
| :--- | :--- |
| `plg list` | Pobiera aktualny spis paczek z rejestru GitHub i wyświetla listę wszystkich wtyczek wraz ze statusem (`[ZAINSTALOWANY]`, `[DOSTĘPNY]`, `(wbudowany)`). |
| `plg get <nazwa>` | Wyświetla szczegółowe informacje o wybranym pluginie (wersja, autor, opis) oraz pyta, czy zainstalować go od razu (`[y/n]`). |
| `plg install <nazwa>` | Pobiera plik `.cpp` z rejestru, kompiluje go na lokalnej maszynie, ładuje na żywo i uruchamia kreator konfiguracji (jeśli plugin go posiada). |
| `plg config <nazwa>` | Ponownie otwiera kreator konfiguracji (`on_configure`) zainstalowanego pluginu. |
| `plg reload <nazwa>` | Przekompilowuje i przeładowuje wtyczkę w locie (przydatne podczas pisania własnych pluginów). |
| `plg rm <nazwa>` | Uruchamia procedurę usuwania pluginu (`on_remove`), wyładowuje bibliotekę z pamięci i usuwa pliki z dysku. |

#### Zmiana adresu rejestru
Domyślnie `plg` korzysta z oficjalnego rejestru zdefiniowanego w kodzie. Możesz wskazać własne repozytorium bez rekompilacji terminala na dwa sposoby:
1. Ustawiając zmienną środowiskową `MOJ_SHELL_REGISTRY="https://raw.githubusercontent.com/<user>/<repo>/main/"`.
2. Zapisując adres URL w pliku `~/.moj-shell/registry.url`.

---

## Dokumentacja SDK — jak pisać własne pluginy w C++

Każdy plugin jest niezależnym plikiem źródłowym `.cpp`. Jedynym wymaganym nagłówkiem po stronie SDK jest `"terminal_sdk.hpp"`. Podczas kompilacji terminal automatycznie przekazuje ścieżkę do katalogu z SDK flagą `-I`.

### Szybki start (minimalny plugin)

Poniższy przykład rejestruje nową komendę `hello` z flagą `--upper`:

```cpp
#include "terminal_sdk.hpp"
#include <iostream>
#include <algorithm>

extern "C" void on_plugin_load(TerminalContext* ctx) {
    ctx->register_command("hello", {"--upper"}, [](const std::vector<std::string>& args) {
        std::string msg = "Cześć z mojego pierwszego pluginu!";
        
        if (!args.empty() && args[0] == "--upper") {
            std::transform(msg.begin(), msg.end(), msg.begin(), ::toupper);
        }
        
        std::cout << msg << "\n";
    }, false);
}
```

Aby przetestować go lokalnie:
1. Zapisz plik jako `~/.moj-shell/plugins/hello.cpp`.
2. Wpisz w terminalu `plg reload hello` (lub zrestartuj terminal).
3. Wpisz `hello` lub `hello --upper`.

---

### Cykl życia pluginu

Terminal komunikuje się z biblioteką wtyczki za pomocą trzech funkcji eksportowanych z wiązaniem `extern "C"` (co zapobiega zmianie nazw symboli przez kompilator C++):

1. **`void on_plugin_load(TerminalContext* ctx)` *(Wymagana)***
   Wywoływana natychmiast po załadowaniu wtyczki do pamięci (przy starcie terminala, po `plg install` oraz po `plg reload`). To tutaj należy zarejestrować wszystkie komendy, skróty klawiszowe, hooki oraz wczytać zapisaną konfigurację.

2. **`void on_configure(TerminalContext* ctx)` *(Opcjonalna)***
   Jeśli funkcja istnieje w pliku pluginu, terminal uruchomi ją automatycznie tuż po zakończeniu `plg install`, a także na każde żądanie użytkownika po wpisaniu `plg config <nazwa>`. Służy do wyświetlania interaktywnego kreatora ustawień.

3. **`bool on_remove(TerminalContext* ctx)` *(Opcjonalna)***
   Wywoływana na początku komendy `plg rm <nazwa>`. Pozwala zapytać użytkownika o potwierdzenie lub posprzątać dodatkowe pliki utworzone przez wtyczkę.
   * Zwrócenie **`true`** pozwala menedżerowi `plg` kontynuować odinstalowywanie i usunąć pliki pluginu.
   * Zwrócenie **`false`** przerywa proces usuwania (np. gdy użytkownik kliknie „Anuluj” w oknie dialogowym).

---

### Referencja API (`TerminalContext`)

Wskaźnik `TerminalContext* ctx` przekazywany do funkcji cyklu życia udostępnia pełny zestaw narzędzi sterujących głównym terminalem:

#### 1. Rejestracja komend
```cpp
ctx->register_command(
    "nazwa_komendy",                          // Nazwa polecenia
    {"-f", "--flag"},                         // Lista flag podpowiadanych przez IntelliSense
    [](const std::vector<std::string>& args) {
        // Kod wykonywany po wywołaniu komendy; `args` zawiera przekazane argumenty
    },
    true                                      // overwrite: true nadpisuje istniejącą komendę
);
```

#### 2. Skróty klawiszowe
```cpp
ctx->register_shortcut("Ctrl+B", [ctx]() {
    // Akcja wykonywana natychmiast po wciśnięciu kombinacji klawiszy
});
```
Wspierane formaty skrótów to m.in. `"Ctrl+A"`–`"Ctrl+Z"`, klawisze funkcyjne `"F1"`–`"F12"` oraz kombinacje z `"Alt+"`.

#### 3. Wygląd i sterowanie buforem wejścia
* `ctx->set_prompt("\033[1;36m[dev]\033[0m > ");` – zmienia znak zachęty terminala (obsługuje kody kolorów ANSI).
* `ctx->inject_input("build -l cpp -f main.cpp");` – wstawia gotowy tekst bezpośrednio do linii wpisywania użytkownika (użytkownik może go jeszcze edytować przed wciśnięciem `Enter`).
* `int code = ctx->run_command("g++ main.cpp -o app");` – uruchamia polecenie systemowe i zwraca jego kod wyjścia (`0` oznacza sukces).

---

### Tworzenie interaktywnych okienek TUI

SDK udostępnia gotowe komponenty interfejsu tekstowego, które otwierają się w alternatywnym buforze ekranu (nie zaśmiecają historii terminala):

#### Okno wielokrotnego wyboru (Checkbox Modal)
```cpp
std::vector<std::string> opcje = {
    "Standard C++20 (-std=c++20)",
    "Optymalizacja (-O3)",
    "Wszystkie ostrzeżenia (-Wall)"
};

// Zwraca wektor zawierający wyłącznie te ciągi znaków, które użytkownik zaznaczył spacją
std::vector<std::string> wybrane = ctx->show_checkbox_modal("OPCJE KOMPILACJI", opcje);
```
*Nawigacja w oknie: `Strzałka góra/dół` – zmiana pozycji, `Spacja` – zaznaczenie/odznaczenie `[x]`, `Enter` – zatwierdzenie wyboru.*

#### Pobieranie tekstu od użytkownika
```cpp
std::string nazwa_projektu = ctx->ask_input("Podaj nazwę nowego projektu: ");
```

---

### Zapis i odczyt konfiguracji

Pluginy mogą trwale zapisywać swoje ustawienia w plikach tekstowych w katalogu `~/.moj-shell/configs/`:

```cpp
// Zapis wartości (klucz, wartość)
ctx->save_config("moj-plugin", "compiler", "g++");

// Odczyt wartości (trzeci parametr to wartość domyślna, jeśli klucz jeszcze nie istnieje)
std::string kompilator = ctx->load_config("moj-plugin", "compiler", "clang++");
```

---

### Przechwytywanie komend (Hooki) i skróty klawiszowe

Dzięki `on_before_command` plugin może zarejestrować funkcję przechwytującą każdy tekst wpisany przez użytkownika tuż po wciśnięciu `Enter`, zanim terminal sprawdzi listę komend:

```cpp
ctx->on_before_command([](std::string& input) {
    // Przykład: własny alias rozwijający ".." na "cd .."
    if (input == "..") {
        input = "cd ..";
    }
});
```

---

### Pełny przykład zaawansowanego pluginu (cykl życia + TUI + konfiguracja)

```cpp
#include "terminal_sdk.hpp"
#include <iostream>
#include <filesystem>

// 1. Konfiguracja uruchamiana po `plg install` lub `plg config cpp-helper`
extern "C" void on_configure(TerminalContext* ctx) {
    auto wybrane = ctx->show_checkbox_modal("KONFIGURACJA CPP-HELPER", {
        "Użyj standardu C++20",
        "Włącz optymalizację -O2",
        "Uruchamiaj program po kompilacji"
    });

    std::string flags = "";
    bool auto_run = false;

    for (const auto& item : wybrane) {
        if (item.find("C++20") != std::string::npos) flags += " -std=c++20";
        if (item.find("-O2") != std::string::npos)   flags += " -O2";
        if (item.find("Uruchamiaj") != std::string::npos) auto_run = true;
    }

    ctx->save_config("cpp-helper", "flags", flags);
    ctx->save_config("cpp-helper", "autorun", auto_run ? "1" : "0");
    std::cout << "[cpp-helper] Konfiguracja została zapisana.\n";
}

// 2. Główna logika wtyczki
extern "C" void on_plugin_load(TerminalContext* ctx) {
    auto uruchom_build = [ctx](const std::vector<std::string>& args) {
        std::string plik = args.empty() ? "main.cpp" : args[0];
        std::string flags = ctx->load_config("cpp-helper", "flags", " -std=c++20");
        bool autorun = ctx->load_config("cpp-helper", "autorun", "0") == "1";

        std::string cmd = "g++ " + plik + flags + " -o app";
        std::cout << "[Build] " << cmd << "\n";

        if (ctx->run_command(cmd) == 0 && autorun) {
            ctx->run_command("./app");
        }
    };

    // Rejestracja komendy `build` oraz podpięcie jej pod skrót F5
    ctx->register_command("build", {"main.cpp"}, uruchom_build, true);
    ctx->register_shortcut("F5", [uruchom_build]() { uruchom_build({}); });
}

// 3. Bezpieczne odinstalowanie przy `plg rm cpp-helper`
extern "C" bool on_remove(TerminalContext* ctx) {
    auto decyzja = ctx->show_checkbox_modal("USUWANIE CPP-HELPER", {
        "Potwierdzam odinstalowanie pluginu",
        "Usuń również zapisane ustawienia"
    });

    if (decyzja.empty()) {
        std::cout << "[PLG] Anulowano usuwanie pluginu.\n";
        return false;
    }

    for (const auto& item : decyzja) {
        if (item.find("ustawienia") != std::string::npos) {
            std::filesystem::remove("configs/cpp-helper.cfg");
        }
    }
    return true;
}
```

---

## Publikowanie własnych wtyczek w rejestrze GitHub

Aby udostępnić nowy plugin przez menedżer `plg`:

1. Wrzuć plik źródłowy `.cpp` do repozytorium rejestru (np. do katalogu `plugins/`).
2. Dopisz nowy obiekt w pliku `index.json`:

```json
{
  "plugins": [
    {
      "name": "cpp-helper",
      "version": "1.0.0",
      "author": "Alanerx809",
      "description": "Kreator kompilacji C++ pod komendą build i skrótem F5",
      "file": "plugins/cpp_helper.cpp",
      "preinstalled": false
    }
  ]
}
```

Po wypchnięciu zmian do repozytorium paczka będzie natychmiast widoczna po wpisaniu `plg list` i gotowa do instalacji przez `plg install cpp-helper`.