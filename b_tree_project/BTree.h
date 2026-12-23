#ifndef BTREE_H
#define BTREE_H

#include "Common.h"
#include "DataFile.h"
#include <string>
#include <vector>
#include <fstream>

// Naglowek pliku indeksu B-drzewa (zapisywany na poczatku pliku)
// INDEX.BIN
struct BTreeHeader {
    int rootPage;       // Numer strony korzenia (-1 oznacza puste drzewo)
    int height;         // Aktualna wysokosc B-drzewa (0 dla pustego drzewa)
    int d;              // Rzad B-drzewa (min. d kluczy, max. 2*d kluczy na stronie)
    int totalPages;     // Calkowita liczba stron zaalokowanych w pliku indeksu
    int freeListHead;   // Poczatek listy wolnych stron zwolnionych przy laczeniu (-1 = brak)
    int keyCount;       // Liczba kluczy przechowywanych w drzewie

    // Tworzy naglowek pustego indeksu dla podanego rzedu drzewa.
    BTreeHeader(int order = DEFAULT_D)
        : rootPage(-1), height(0), d(order), totalPages(0), freeListHead(-1), keyCount(0) {
    }
};

// Pojedynczy wezel B-drzewa
struct BTreePage {
    int m;                              // Aktualna liczba rekordow (kluczy) na stronie
    int parent;                         // Wskaznik na strone rodzica (-1 = brak / korzen)
    bool isLeaf;                        // Czy strona jest lisciem
    int nextFree;                       // Jesli strona jest wolna: wskaznik na kolejna wolna strone
    IndexEntry entries[2 * MAX_D];      // Tablica par (klucz, adres w pliku glownym)
    int children[2 * MAX_D + 1];        // Tablica wskaznikow na strony potomne (-1 = NIL)

    // Tworzy pusty lisc. Wartosc -1 oznacza brak rodzica i dzieci.
    BTreePage() : m(0), parent(-1), isLeaf(true), nextFree(-1) {
        for (int i = 0; i < 2 * MAX_D + 1; i++) {
            children[i] = -1;
        }
    }
};

// Pojedyncza ramka bufora RAM dla stron B-drzewa
struct BTreeBufferFrame {
    int pageId;
    BTreePage page;
    bool dirty;
    long long lastUsed;

    // Inicjuje pusta ramke w buforze indeksu.
    BTreeBufferFrame() : pageId(-1), dirty(false), lastUsed(0) {}
};

// Wynik wyszukiwania klucza w B-drzewie
struct SearchResult {
    bool found;         // Czy klucz zostal znaleziony
    int pageId;         // Numer strony, na ktorej znaleziono klucz (lub liscia, gdzie zakonczono szukanie)
    int index;          // Indeks klucza na stronie (lub pozycja wstawienia)
    int address;        // Adres rekordu w pliku glownym (jesli found == true)

    // Inicjuje wynik wyszukiwania bez trafienia i bez adresu danych.
    SearchResult() : found(false), pageId(-1), index(0), address(-1) {}
};

// Klasa implementujaca B-drzewo na dysku z buforowaniem stron i ponownym uzyciem wolnych stron
class BTree {
private:
    std::string filename;
    std::fstream file;
    BTreeHeader header;
    DataFile& dataFile; // glowny plik z danymi

    std::vector<BTreeBufferFrame> buffer;
    int bufferCap;
    long long accessCounter;

    // Operacje  na pliku i buforze
    void writeHeader();
    void readHeader();
    void readPageFromDisk(int pageId, BTreePage& outPage, IOStats& stats);
    void writePageToDisk(int pageId, const BTreePage& page, IOStats& stats);
    int selectVictimFrame(IOStats& stats);

    // Pobiera strone przez bufor RAM (do odczytu)
    void fetchPage(int pageId, BTreePage& outPage, IOStats& stats);

    // Zapisuje zmodyfikowana strone do bufora RAM (oznacza jako dirty)
    void storePage(int pageId, const BTreePage& page, IOStats& stats);

    // Alokuje nowa strone (najpierw sprawdza liste wolnych stron freeListHead!)
    int allocatePage(const BTreePage& initialPage, IOStats& stats);

    // Zwalnia strone i dopisuje ja na liste wolnych stron do ponownego uzycia
    void freePage(int pageId, IOStats& stats);

    // --- Pomocnicze operacje algorytmu B-drzewa ---
    // Wyszukiwanie binarne (bisekcja) na pojedynczej stronie
    int searchInPage(const BTreePage& page, int key, bool& found) const;

    // Aktualizuje pole parent w dzieciach strony (po przeniesieniu dzieci miedzy wezlami)
    void updateChildrenParent(const BTreePage& page, int pageId, int fromIdx, int toIdx, IOStats& stats);

    // Kompensacja przy wstawianiu (przepe³nienie)
    bool tryInsertCompensation(int currPageId, BTreePage& currPage,
        const IndexEntry& newEntry, int newRightChild,
        IOStats& stats);

    // Kompensacja przy usuwaniu (niedomiar)
    bool tryDeleteCompensation(int currPageId, BTreePage& currPage, IOStats& stats);

    // Laczenie stron (merge) przy usuwaniu, gdy kompensacja jest niemozliwa
    void mergeWithSibling(int currPageId, BTreePage& currPage, int& nextParentId, IOStats& stats);

    // Rekurencyjne przechodzenie drzewa w kolejnosci rosnacej kluczy (in-order)
    void traverseInOrderRec(int pageId, IOStats& stats);

    // Pomocnicze wczytywanie strony do celow diagnostycznych (nie zlicza I/O!)
    void peekPage(int pageId, BTreePage& outPage);

    // Rekurencyjne wyswietlanie struktury B-drzewa
    void printSubtree(int pageId, int level);

public:
    BTree(const std::string& indexPath, DataFile& df, int order = DEFAULT_D, int bufCapacity = DEFAULT_IDX_BUF);
    ~BTree();

    // Tworzy nowe puste drzewo lub otwiera istniejace
    void openOrCreate(bool createNew, int order = DEFAULT_D);

    // Wyszukuje klucz w B-drzewie (algorytm ze slajdu 8)
    SearchResult search(int key, IOStats& stats);

    // Odczytuje pelny rekord danych dla zadanego klucza
    bool readRecord(int key, DataRecord& outRec, IOStats& stats);

    // Wstawia nowy rekord (algorytm ze slajdow 9-12: kompensacja, a potem split)
    // Zwraca false, jesli klucz juz istnieje
    bool insert(const DataRecord& rec, IOStats& stats);

    // Aktualizuje dane rekordu (a, b, c) dla istniejacego klucza
    bool update(int key, int newA, int newB, int newC, IOStats& stats);

    // Usuwa rekord o podanym kluczu (algorytm ze slajdow 13-14: kompensacja, a potem merge)
    bool remove(int key, IOStats& stats);

    // Przeglada cala zawartosc pliku zgodnie z kolejnoscia wartosci klucza
    void printAllSorted(IOStats& stats);

    // Wyswietla czytelna dla czlowieka strukture B-drzewa (nie wlicza I/O)
    void printTree();

    // Zrzuca wszystkie zmodyfikowane strony bufora na dysk
    void flushAll(IOStats& stats);

    void clearBuffer();

    // Gettery do statystyk i eksperymentow
    // Zwraca rzad d, od ktorego zalezy pojemnosc wezla.
    int getOrder() const { return header.d; }
    // Zwraca liczbe poziomow drzewa.
    int getHeight() const { return header.height; }
    // Zwraca liczbe wpisow w calym drzewie.
    int getKeyCount() const { return header.keyCount; }
    // Zwraca liczbe przydzielonych stron indeksu, takze wolnych.
    int getTotalPages() const { return header.totalPages; }
    // Zwraca pierwsza wolna strone indeksu albo -1.
    int getFreeListHead() const { return header.freeListHead; }
    // Zwraca liczbe ramek w buforze indeksu.
    int getBufferCapacity() const { return bufferCap; }
    void setBufferCapacity(int newCap, IOStats& stats);
};

#endif // BTREE_H
