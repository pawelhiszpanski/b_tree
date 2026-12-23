#ifndef COMMON_H
#define COMMON_H

#include <iostream>
#include <fstream>
#include <string>
#include <vector>

const int DEFAULT_D = 2;          // Domyslny rzad B-drzewa (min. d kluczy, max. 2*d kluczy na stronie)
const int MAX_D = 50;             // Maksymalny obslugiwany rzad drzewa (do eksperymentow z duzym d)
const int DATA_PAGE_SIZE = 4;     // Liczba rekordow danych na jednej stronie pliku glownego
const int DEFAULT_DATA_BUF = 4;   // Domyslna liczba stron w buforze RAM dla pliku danych
const int DEFAULT_IDX_BUF = 8;    // Domyslna liczba stron w buforze RAM dla indeksu (min. h + 1)

// Rekord przechowywany w pliku glownym z danymi
// DANE.BIN
struct DataRecord {
    int key;        // Klucz glowny rekordu (liczba naturalna >= 0)
    int a, b, c;    // Pola danych (z zadania 1)
    bool active;    // Czy rekord jest aktywny (false = usuniety slot na liscie wolnych miejsc)
    int nextFree;   // Jesli active == false, wskazuje kolejny wolny adres (-1 = koniec listy)

    DataRecord() : key(-1), a(0), b(0), c(0), active(false), nextFree(-1) {}
    DataRecord(int k, int va, int vb, int vc)
        : key(k), a(va), b(vb), c(vc), active(true), nextFree(-1) {
    }
};

// Pojedynczy wpis w indeksie B-drzewa: para (klucz, adres rekordu)
// INDEKS.BIN
struct IndexEntry {
    int key;        // Klucz rekordu
    int address;    // Numer slotu (indeks rekordu)

    IndexEntry() : key(0), address(-1) {}
    IndexEntry(int k, int addr) : key(k), address(addr) {}
};

// Statystyki operacji dyskowych (odczyty i zapisy calych stron)
struct IOStats {
    int dataReads = 0;
    int dataWrites = 0;
    int indexReads = 0;
    int indexWrites = 0;

    void reset() { dataReads = dataWrites = indexReads = indexWrites = 0; }
    int totalReads() const { return dataReads + indexReads; }
    int totalWrites() const { return dataWrites + indexWrites; }
    int totalIO() const { return totalReads() + totalWrites(); }
};

#endif // COMMON_H
