#include "Common.h"
#include "DataFile.h"
#include "BTree.h"

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <cstdlib>
#include <ctime>

#define CREATE_NEW_FILES true

// Pomocnicza funkcja wypisujaca statystyki I/O po pojedynczej operacji
// Wypisuje transfery stron wykonane w trakcie jednej komendy, osobno dla indeksu i danych.
void printIOStats(const IOStats& stats) {
    std::cout << "[I/O] Indeks: odczyty=" << stats.indexReads
        << ", zapisy=" << stats.indexWrites
        << " | Dane: odczyty=" << stats.dataReads
        << ", zapisy=" << stats.dataWrites
        << " | RAZEM: " << stats.totalIO() << " stron\n";
}

// Wyswietla pelna zawartosc obu plikow (indeksu i danych)
// Pokazuje drzewo i fizyczny uklad danych bez zmiany zawartosci bazy.
void showStructure(BTree& btree, DataFile& dataFile) {
    btree.printTree();
    dataFile.printContents();
}

// Wykonuje pojedyncza komende tekstowa (uzywane zarowno w trybie interaktywnym, jak i z pliku)
// Rozpoznaje polecenie i jego argumenty, wywoluje odpowiednia operacje oraz pokazuje wynik. Q zwraca false.
bool executeCommand(const std::string& line, BTree& btree, DataFile& dataFile, bool& autoView) {
    std::istringstream iss(line);
    std::string cmd;
    if (!(iss >> cmd)) {
        return true; // Pusta linia
    }

    // Ignorujemy komentarze w pliku testowym
    if (cmd[0] == '#' || (cmd.size() >= 2 && cmd[0] == '/' && cmd[1] == '/')) {
        return true;
    }

    // Zamiana pierwszej litery na wielka dla wygody uzytkownika
    char op = static_cast<char>(toupper(static_cast<unsigned char>(cmd[0])));
    // Swieze liczniki dla biezacego polecenia. Zawartosc buforow pozostaje w RAM.
    IOStats stats;

    if (op == 'I') {
        int key, a, b, c;
        if (!(iss >> key >> a >> b >> c)) {
            std::cout << "Blad skladni! Uzyj: I <klucz> <a> <b> <c>\n";
            return true;
        }
        if (key < 0) {
            std::cout << "Blad: klucz musi byc liczba naturalna (>= 0).\n";
            return true;
        }
        DataRecord rec(key, a, b, c);
        bool ok = btree.insert(rec, stats);
        if (ok) {
            std::cout << "Wstawiono rekord (klucz=" << key << ", dane=(" << a << "," << b << "," << c << ")).\n";
        }
        else {
            std::cout << "Nie wstawiono: klucz " << key << " juz istnieje w B-drzewie!\n";
        }
        printIOStats(stats);
        if (ok && autoView) showStructure(btree, dataFile);

    }
    else if (op == 'R') {
        int key;
        if (!(iss >> key)) {
            std::cout << "Blad skladni! Uzyj: R <klucz>\n";
            return true;
        }
        DataRecord rec;
        if (btree.readRecord(key, rec, stats)) {
            std::cout << "Znaleziono rekord: klucz=" << rec.key
                << ", dane=(" << rec.a << ", " << rec.b << ", " << rec.c << ")\n";
        }
        else {
            std::cout << "Nie znaleziono rekordu o kluczu " << key << ".\n";
        }
        printIOStats(stats);

    }
    else if (op == 'U') {
        int key, a, b, c;
        if (!(iss >> key >> a >> b >> c)) {
            std::cout << "Blad skladni! Uzyj: U <klucz> <a> <b> <c>\n";
            return true;
        }
        bool ok = btree.update(key, a, b, c, stats);
        if (ok) {
            std::cout << "Zaktualizowano rekord o kluczu " << key
                << " na (" << a << "," << b << "," << c << ").\n";
        }
        else {
            std::cout << "Nie znaleziono rekordu o kluczu " << key << " do aktualizacji.\n";
        }
        printIOStats(stats);
        if (ok && autoView) showStructure(btree, dataFile);

    }
    else if (op == 'D') {
        int key;
        if (!(iss >> key)) {
            std::cout << "Blad skladni! Uzyj: D <klucz>\n";
            return true;
        }
        bool ok = btree.remove(key, stats);
        if (ok) {
            std::cout << "Usunieto rekord o kluczu " << key << ".\n";
        }
        else {
            std::cout << "Nie znaleziono rekordu o kluczu " << key << " do usuniecia.\n";
        }
        printIOStats(stats);
        if (ok && autoView) showStructure(btree, dataFile);

    }
    else if (op == 'P') {
        btree.printAllSorted(stats);
        printIOStats(stats);

    }
    else if (op == 'V') {
        showStructure(btree, dataFile);

    }
    else if (op == 'A') {
        autoView = !autoView;
        std::cout << "Automatyczne wyswietlanie po zmianach: "
            << (autoView ? "WLACZONE" : "WYLACZONE") << "\n";

    }
    else if (op == 'G') {
        int n;
        if (!(iss >> n) || n <= 0) {
            std::cout << "Blad skladni! Uzyj: G <liczba_rekordow>\n";
            return true;
        }
        int inserted = 0;
        int attempts = 0;
        // Generujemy N losowych rekordow o unikalnych kluczach z zakresu [1, N*10]
        int maxKey = n * 10 + 100;
        while (inserted < n && attempts < n * 20) {
            attempts++;
            int key = 1 + rand() % maxKey;
            int a = 1 + rand() % 100;
            int b = 1 + rand() % 100;
            int c = 1 + rand() % 100;
            if (btree.insert(DataRecord(key, a, b, c), stats)) {
                inserted++;
            }
        }
        std::cout << "Wygenerowano i wstawiono " << inserted << " losowych rekordow.\n";
        printIOStats(stats);
        if (autoView) showStructure(btree, dataFile);

    }
    else if (op == 'F') {
        std::string fname;
        if (!(iss >> fname)) {
            std::cout << "Blad skladni! Uzyj: F <nazwa_pliku>\n";
            return true;
        }
        std::ifstream testFile(fname);
        if (!testFile.is_open()) {
            std::cout << "Nie udalo sie otworzyc pliku testowego: " << fname << "\n";
            return true;
        }
        std::cout << "\n=== WYKONYWANIE POLECEN Z PLIKU: " << fname << " ===\n";
        std::string fileLine;
        int lineNo = 0;
        while (std::getline(testFile, fileLine)) {
            lineNo++;
            // Pomijamy puste linie i komentarze przy wypisywaniu
            std::istringstream check(fileLine);
            std::string firstWord;
            if (!(check >> firstWord)) continue;
            if (firstWord[0] == '#' || (firstWord.size() >= 2 && firstWord[0] == '/' && firstWord[1] == '/')) continue;

            std::cout << "\n[Linia " << lineNo << "] > " << fileLine << "\n";
            if (!executeCommand(fileLine, btree, dataFile, autoView)) {
                break;
            }
        }
        std::cout << "=== KONIEC PLIKU TESTOWEGO ===\n";

    }
    else if (op == 'C') {
        int newD = btree.getOrder();
        int newIdxBuf = btree.getBufferCapacity();
        std::cout << "Podaj nowy rzad drzewa d (1-" << MAX_D << ", domyslnie " << DEFAULT_D << "): ";
        if (!(std::cin >> newD)) {
            std::cin.clear();
            newD = DEFAULT_D;
        }
        std::cout << "Podaj pojemnosc bufora indeksu (min 2, domyslnie " << DEFAULT_IDX_BUF << "): ";
        if (!(std::cin >> newIdxBuf)) {
            std::cin.clear();
            newIdxBuf = DEFAULT_IDX_BUF;
        }
        std::string dummy;
        std::getline(std::cin, dummy);

        dataFile.openOrCreate(true);
        btree.setBufferCapacity(newIdxBuf, stats);
        btree.openOrCreate(true, newD);
        std::cout << "Zresetowano pliki bazy (d=" << btree.getOrder()
            << ", bufor indeksu=" << btree.getBufferCapacity() << ").\n";

    }
    else if (op == 'Q') {
        return false; // Zakonczenie programu
    }
    else {
        std::cout << "Nieznana komenda: " << cmd << "\n";
    }

    return true;
}

// Wypisuje dostepne polecenia z kolejnoscia argumentow.
void printHelp() {
    std::cout << "\n==================== MENU KOMEND (B-DRZEWO) ====================\n"
        << "  I <k> <a> <b> <c>  - Wstaw rekord o kluczu k i polach (a,b,c)\n"
        << "  R <k>              - Odczytaj rekord o kluczu k\n"
        << "  U <k> <a> <b> <c>  - Aktualizuj dane rekordu o kluczu k\n"
        << "  D <k>              - Usun rekord o kluczu k\n"
        << "  P                  - Przegladaj plik wg rosnacych kluczy\n"
        << "  V                  - Wyswietl strukture B-drzewa i pliku danych\n"
        << "  A                  - Wlacz/wylacz auto-podglad po kazdej zmianie\n"
        << "  G <N>              - Wygeneruj i wstaw N losowych rekordow\n"
        << "  F <plik>           - Wczytaj i wykonaj polecenia z pliku\n"
        << "  C                  - Wyczysc baze i zmien parametry (d, bufor)\n"
        << "  H                  - Pokaz te pomoc\n"
        << "  Q                  - Zapisz bufory i zakoncz program\n"
        << "================================================================\n";
}

// Ustawia parametry, uruchamia baze i czyta polecenia z pliku lub konsoli. Przed wyjsciem oproznia bufory.
int main(int argc, char* argv[]) {
    srand(static_cast<unsigned int>(time(NULL)));

    int d = DEFAULT_D;
    int idxBuf = DEFAULT_IDX_BUF;
    bool autoView = false;
    std::string initialTestFile = "";

    // Prosta obsluga opcjonalnych argumentow wiersza polecen (przydatne do skryptow eksperymentalnych)
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--d" && i + 1 < argc) {
            d = std::atoi(argv[++i]);
        }
        else if (arg == "--buf" && i + 1 < argc) {
            idxBuf = std::atoi(argv[++i]);
        }
        else if (arg == "--file" && i + 1 < argc) {
            initialTestFile = argv[++i];
        }
    }

    DataFile dataFile("dane.bin", DEFAULT_DATA_BUF);
    BTree btree("indeks.bin", dataFile, d, idxBuf);

    // Przy starcie otwieramy obie czesci bazy zgodnie z CREATE_NEW_FILES.
    dataFile.openOrCreate(CREATE_NEW_FILES);
    btree.openOrCreate(CREATE_NEW_FILES, d);

    std::cout << "B-drzewo | Rzad d=" << btree.getOrder()
        << " | Rozmiar strony danych=" << DATA_PAGE_SIZE << " rekordow\n";

    // Jesli podano plik testowy jako argument, wykonujemy go od razu
    if (!initialTestFile.empty()) {
        executeCommand("F " + initialTestFile, btree, dataFile, autoView);
        IOStats flushStats;
        btree.flushAll(flushStats);
        dataFile.flushAll(flushStats);
        return 0;
    }

    printHelp();

    std::string line;
    while (true) {
        std::cout << "\n> ";
        if (!std::getline(std::cin, line)) {
            break;
        }
        // Obsluga komendy H (pomoc)
        std::istringstream iss(line);
        std::string first;
        if (iss >> first && (first == "H" || first == "h")) {
            printHelp();
            continue;
        }
        if (!executeCommand(line, btree, dataFile, autoView)) {
            break;
        }
    }

    IOStats flushStats;
    btree.flushAll(flushStats);
    dataFile.flushAll(flushStats);
    std::cout << "Zakonczono. Bufory zapisane na dysk (dodatkowe I/O przy zamknieciu: "
        << flushStats.totalIO() << ").\n";
    return 0;
}
