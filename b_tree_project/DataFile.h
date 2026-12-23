#ifndef DATA_FILE_H
#define DATA_FILE_H

#include "Common.h"
#include <string>
#include <vector>
#include <fstream>

// Naglowek pliku glownego z danymi -> na poczatku pliku
struct DataFileHeader {
    int totalSlots;      // Calkowita liczba slotow w pliku (zajetych + wolnych)
    int activeCount;     // Liczba aktualnie aktywnych rekordow
    int firstFreeSlot;   // Adres pierwszego wolnego slotu (-1 jesli brak wolnych miejsc)

    // Inicjuje pusty plik danych, bez przydzielonych miejsc.
    DataFileHeader() : totalSlots(0), activeCount(0), firstFreeSlot(-1) {}
};

// Pojedyncza strona dyskowa w pliku glownym
struct DataPage {
    DataRecord records[DATA_PAGE_SIZE];
};

// Pojedyncza ramka w buforze RAM dla pliku danych
struct DataBufferFrame {
    int pageId;          // Numer strony (-1 oznacza pusta ramke)
    DataPage page;       // Zawartosc strony
    bool dirty;          // Czy strona zostala zmodyfikowana w RAM i wymaga zapisu na dysk
    long long lastUsed;  // Znacznik czasu ostatniego uzycia (do polityki LRU)

    // Inicjuje pusta ramke, do ktorej pozniej trafi jedna strona danych.
    DataBufferFrame() : pageId(-1), dirty(false), lastUsed(0) {}
};

// Klasa zarzadzajaca plikiem glownym z danymi (warstwa blokowa + buforowanie + lista wolnych miejsc)
class DataFile {
private:
    std::string filename;
    std::fstream file;
    DataFileHeader header;

    std::vector<DataBufferFrame> buffer; // Bufor stron w pamieci operacyjnej (RAM)
    int bufferCap;                       // Maksymalna liczba stron w buforze
    long long accessCounter;             // Licznik do algorytmu zastepowania stron LRU

    // Fizyczny odczyt strony z dysku
    void readPageFromDisk(int pageId, DataPage& outPage, IOStats& stats);

    // Fizyczny zapis strony na dysk
    void writePageToDisk(int pageId, const DataPage& page, IOStats& stats);

    // Zapisuje naglowek na poczatek pliku
    void writeHeader();

    // Wczytuje naglowek z poczatku pliku
    void readHeader();

    // Pobiera wskaznik do strony w buforze (jesli jej nie ma, wczytuje z dysku wg LRU)
    DataPage* getPage(int pageId, IOStats& stats, bool markDirty);

    // Wyznacza indeks ramki do zastapienia (pusta lub najdawniej uzywana - LRU)
    int selectVictimFrame(IOStats& stats);

public:
    DataFile(const std::string& path, int bufCapacity = DEFAULT_DATA_BUF);
    ~DataFile();

    // Otwiera lub tworzy nowy pusty plik danych
    void openOrCreate(bool createNew);

    // Wstawia nowy rekord i zwraca jego adres (slot) w pliku glownym
    // Wykorzystuje zwolnione sloty z listy wolnych miejsc, jesli istnieja
    int insertRecord(const DataRecord& rec, IOStats& stats);

    // Odczytuje rekord spod zadanego adresu
    bool readRecord(int address, DataRecord& outRec, IOStats& stats);

    // Aktualizuje pola (a, b, c) istniejacego rekordu pod zadanym adresem
    bool updateRecord(int address, const DataRecord& newRec, IOStats& stats);

    // Usuwa rekord (oznacza jako nieaktywny i dopisuje do listy wolnych miejsc)
    bool removeRecord(int address, IOStats& stats);

    // Zrzuca wszystkie zmodyfikowane strony z bufora na dysk
    void flushAll(IOStats& stats);

    // Czysci zawartosc bufora (bez zapisu - uzywane przy resetowaniu pliku)
    void clearBuffer();

    // Zwraca statystyki rozmiaru pliku danych
    // Zwraca liczbe aktywnych rekordow.
    int getActiveCount() const { return header.activeCount; }
    // Zwraca liczbe przydzielonych miejsc, lacznie ze zwolnionymi.
    int getTotalSlots() const { return header.totalSlots; }
    int getTotalPages() const;
    // Zwraca adres pierwszego miejsca do ponownego uzycia albo -1.
    int getFirstFreeSlot() const { return header.firstFreeSlot; }

    // Wyswietla czytelna dla czlowieka zawartosc pliku danych (nie wlicza I/O)
    void printContents();
};

#endif // DATA_FILE_H
