#include "DataFile.h"
#include <iostream>
#include <iomanip>

// Przygotowuje bufor stron danych z co najmniej jedna ramka i zapamietuje nazwe pliku.
DataFile::DataFile(const std::string& path, int bufCapacity)
    : filename(path), bufferCap(bufCapacity), accessCounter(0) {
    if (bufferCap < 1) bufferCap = 1;
    buffer.resize(bufferCap);
}

// Zapisuje oczekujace zmiany i zamyka otwarty plik danych.
DataFile::~DataFile() {
    if (file.is_open()) {
        // Przy zamykaniu zapisujemy ewentualne brudne strony z bufora
        IOStats dummy;
        flushAll(dummy);
        file.close();
    }
}

// Otwiera plik danych i wczytuje jego naglowek albo tworzy pusty plik. createNew = true nadpisuje stara baze.
void DataFile::openOrCreate(bool createNew) {
    if (file.is_open()) {
        file.close();
    }
    clearBuffer();

    if (createNew) {
        // Tworzymy nowy pusty plik binarny i zapisujemy poczatkowy naglowek
        file.open(filename, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        header = DataFileHeader();
        writeHeader();
        return;
    }

    // Probujemy otworzyc istniejacy plik
    file.open(filename, std::ios::binary | std::ios::in | std::ios::out);
    if (!file.is_open()) {
        // Jesli nie istnieje, tworzymy nowy
        file.clear();
        file.open(filename, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        header = DataFileHeader();
        writeHeader();
    }
    else {
        readHeader();
    }
}

// Oznacza wszystkie ramki jako puste i zeruje licznik LRU. Nie wykonuje zapisow.
void DataFile::clearBuffer() {
    for (int i = 0; i < bufferCap; i++) {
        buffer[i].pageId = -1;
        buffer[i].dirty = false;
        buffer[i].lastUsed = 0;
    }
    accessCounter = 0;
}

// Zapisuje na poczatku pliku liczniki rekordow i numer pierwszego wolnego miejsca.
void DataFile::writeHeader() {
    file.clear();
    file.seekp(0, std::ios::beg);       // ustawia miejsce zapisu
    file.write(reinterpret_cast<const char*>(&header), sizeof(DataFileHeader));
    file.flush();
}

// Wczytuje naglowek z poczatku pliku. Przy bledzie odczytu ustawia domyslny naglowek.
void DataFile::readHeader() {
    file.clear();
    file.seekg(0, std::ios::beg);       // ustawia miejsce zapisu
    file.read(reinterpret_cast<char*>(&header), sizeof(DataFileHeader));
    if (!file) {
        file.clear();
        header = DataFileHeader();
    }
}

// Wczytuje strone z czterema miejscami na rekordy i dolicza odczyt danych.
void DataFile::readPageFromDisk(int pageId, DataPage& outPage, IOStats& stats) {
    // Pozycja strony w pliku: najpierw naglowek, potem kolejne strony danych
    std::streamoff offset = sizeof(DataFileHeader) + static_cast<std::streamoff>(pageId) * sizeof(DataPage);
    file.clear();
    file.seekg(offset, std::ios::beg);
    file.read(reinterpret_cast<char*>(&outPage), sizeof(DataPage));

    if (!file) {
        // Jesli strona nie zostala jeszcze zapisana na dysku (np. nowa strona na koncu), zerujemy ja
        file.clear();
        outPage = DataPage();
    }
    stats.dataReads++;
}

// Zapisuje wszystkie miejsca z jednej strony i dolicza zapis danych.
void DataFile::writePageToDisk(int pageId, const DataPage& page, IOStats& stats) {
    std::streamoff offset = sizeof(DataFileHeader) + static_cast<std::streamoff>(pageId) * sizeof(DataPage);
    file.clear();
    file.seekp(offset, std::ios::beg);
    file.write(reinterpret_cast<const char*>(&page), sizeof(DataPage));
    file.flush();
    stats.dataWrites++;
}

// Wybiera wolna ramke albo najdawniej uzywana. Zmieniona strone zapisuje przed jej zastapieniem.
int DataFile::selectVictimFrame(IOStats& stats) {
    // Szukamy wolnej ramki w buforze
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == -1) {
            return i;
        }
    }

    // Jesli wszystkie ramki zajete, wybieramy najdawniej uzywana (LRU)
    int victim = 0;
    for (int i = 1; i < bufferCap; i++) {
        if (buffer[i].lastUsed < buffer[victim].lastUsed) {
            victim = i;
        }
    }

    // Jesli ofiara byla modyfikowana (dirty), zapisujemy ja na dysk przed nadpisaniem
    if (buffer[victim].dirty) {
        writePageToDisk(buffer[victim].pageId, buffer[victim].page, stats);
        buffer[victim].dirty = false;
    }

    return victim;
}

// Zwraca wskaznik do strony w ramce. Przy braku w RAM odczytuje strone z pliku. markDirty zglasza potrzebe pozniejszego zapisu.
DataPage* DataFile::getPage(int pageId, IOStats& stats, bool markDirty) {
    // Kazde pobranie strony odswieza kolejnosc LRU, rowniez przy trafieniu w RAM.
    accessCounter++;

    // Sprawdzamy czy strona jest juz w buforze RAM
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == pageId) {
            buffer[i].lastUsed = accessCounter;
            if (markDirty) buffer[i].dirty = true;
            return &buffer[i].page;
        }
    }

    // Brak w buforze - musimy zwolnic ramke i wczytac strone z dysku
    int frameIdx = selectVictimFrame(stats);
    readPageFromDisk(pageId, buffer[frameIdx].page, stats);
    buffer[frameIdx].pageId = pageId;
    buffer[frameIdx].dirty = markDirty;
    buffer[frameIdx].lastUsed = accessCounter;

    return &buffer[frameIdx].page;
}

// Najpierw bierze miejsce z listy wolnych. Gdy lista jest pusta, przydziela adres na koncu pliku.
// Zwraca numer slotu, ktory BTree zapisze obok klucza.
int DataFile::insertRecord(const DataRecord& rec, IOStats& stats) {
    int address;

    if (header.firstFreeSlot != -1) {
        // Ponowne wykorzystanie miejsca zwolnionego podczas usuwania
        address = header.firstFreeSlot;
        int pageId = address / DATA_PAGE_SIZE;
        int slot = address % DATA_PAGE_SIZE;

        DataPage* page = getPage(pageId, stats, true);
        // Zapisujemy kolejny wolny slot z usuwanego rekordu jako nowy poczatek listy wolnych
        header.firstFreeSlot = page->records[slot].nextFree;
        page->records[slot] = rec;
        page->records[slot].active = true;
        page->records[slot].nextFree = -1;
    }
    else {
        // Brak wolnych miejsc - dopisujemy na koniec pliku
        address = header.totalSlots;
        int pageId = address / DATA_PAGE_SIZE;
        int slot = address % DATA_PAGE_SIZE;

        DataPage* page = nullptr;
        if (slot == 0) {
            // Pierwszy rekord na calkiem nowej stronie - nie musimy jej wczytywac z dysku!
            // Rezerwujemy ramke w buforze dla nowej pustej strony.
            accessCounter++;
            int frameIdx = selectVictimFrame(stats);
            buffer[frameIdx].page = DataPage();
            buffer[frameIdx].pageId = pageId;
            buffer[frameIdx].dirty = true;
            buffer[frameIdx].lastUsed = accessCounter;
            page = &buffer[frameIdx].page;
        }
        else {
            // Strona juz istnieje (jest niepelna), wiec pobieramy ja przez bufor
            page = getPage(pageId, stats, true);
        }

        page->records[slot] = rec;
        page->records[slot].active = true;
        page->records[slot].nextFree = -1;
        header.totalSlots++;
    }

    // Przy ponownym uzyciu slotu rosnie tylko liczba aktywnych rekordow.
    header.activeCount++;
    writeHeader();
    return address;
}

// Z adresu wylicza numer strony i miejsce. Kopiuje aktywny rekord do outRec, a przy braku zwraca false.
bool DataFile::readRecord(int address, DataRecord& outRec, IOStats& stats) {
    if (address < 0 || address >= header.totalSlots) {
        return false;
    }
    int pageId = address / DATA_PAGE_SIZE;
    int slot = address % DATA_PAGE_SIZE;

    DataPage* page = getPage(pageId, stats, false);
    if (!page->records[slot].active) {
        return false;
    }
    outRec = page->records[slot];
    return true;
}

// Zmienia tylko pola a, b, c aktywnego rekordu. Adres i klucz nie zmieniaja sie.
bool DataFile::updateRecord(int address, const DataRecord& newRec, IOStats& stats) {
    if (address < 0 || address >= header.totalSlots) {
        return false;
    }
    int pageId = address / DATA_PAGE_SIZE;
    int slot = address % DATA_PAGE_SIZE;

    DataPage* page = getPage(pageId, stats, true);
    if (!page->records[slot].active) {
        return false;
    }

    // Aktualizujemy dane rekordu (zachowujac klucz i status active)
    page->records[slot].a = newRec.a;
    page->records[slot].b = newRec.b;
    page->records[slot].c = newRec.c;
    return true;
}

// Oznacza rekord jako nieaktywny i dopina jego adres na poczatek listy wolnych miejsc.
bool DataFile::removeRecord(int address, IOStats& stats) {
    if (address < 0 || address >= header.totalSlots) {
        return false;
    }
    int pageId = address / DATA_PAGE_SIZE;
    int slot = address % DATA_PAGE_SIZE;

    DataPage* page = getPage(pageId, stats, true);
    // jesli miejsce juz jest wolne
    if (!page->records[slot].active) {
        return false;
    }

    // Oznaczamy slot jako wolny i dopinamy go na poczatek listy wolnych miejsc
    page->records[slot].active = false;
    page->records[slot].nextFree = header.firstFreeSlot;
    header.firstFreeSlot = address;
    // totalSlots pozostaje bez zmian, bo zwolnione miejsce nadal istnieje
    header.activeCount--;
    writeHeader();
    return true;
}

// Zapisuje wszystkie strony czekajace na zapis, czysci flagi dirty i zapisuje naglowek.
void DataFile::flushAll(IOStats& stats) {
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId != -1 && buffer[i].dirty) {
            writePageToDisk(buffer[i].pageId, buffer[i].page, stats);
            buffer[i].dirty = false;
        }
    }
    if (file.is_open()) {
        writeHeader();
    }
}

// dzieli liczbe przydzielonych miejsc przez 4 i zaokragla w gore
// Zwraca liczbe stron potrzebnych na wszystkie dotad przydzielone miejsca, takze zwolnione.
int DataFile::getTotalPages() const {
    if (header.totalSlots == 0) return 0;
    return (header.totalSlots + DATA_PAGE_SIZE - 1) / DATA_PAGE_SIZE;
}

// Wypisuje strony danych w kolejnosci pliku, pokazujac aktywne rekordy, wolne miejsca i nieprzydzielone sloty.
void DataFile::printContents() {
    std::cout << "\n--- ZAWARTOSC PLIKU DANYCH (" << filename << ") ---\n";
    std::cout << "Aktywne rekordy: " << header.activeCount
        << " | Sloty ogolem: " << header.totalSlots
        << " | Strony: " << getTotalPages()
        << " | Pierwszy wolny slot: " << header.firstFreeSlot << "\n";

    if (header.totalSlots == 0) {
        std::cout << "(Plik danych jest pusty)\n";
        return;
    }

    int pages = getTotalPages();
    for (int p = 0; p < pages; p++) {
        // Tymczasowa kopia do wyswietlenia nie zajmuje ramki LRU.
        DataPage page;
        bool inBuffer = false;

        // Sprawdzamy najpierw w buforze (bez modyfikacji LRU i bez zliczania I/O)
        for (int i = 0; i < bufferCap; i++) {
            if (buffer[i].pageId == p) {
                page = buffer[i].page;
                inBuffer = true;
                break;
            }
        }

        if (!inBuffer) {
            std::streamoff offset = sizeof(DataFileHeader) + static_cast<std::streamoff>(p) * sizeof(DataPage);
            file.clear();
            file.seekg(offset, std::ios::beg);
            file.read(reinterpret_cast<char*>(&page), sizeof(DataPage));
            if (!file) file.clear();
        }

        std::cout << "Strona " << p << (inBuffer ? " [RAM]" : " [DISK]") << ": ";
        for (int s = 0; s < DATA_PAGE_SIZE; s++) {
            int addr = p * DATA_PAGE_SIZE + s;
            if (addr >= header.totalSlots) {
                std::cout << "[PUSTY] ";
            }
            else if (page.records[s].active) {
                std::cout << "[@" << addr << " k=" << page.records[s].key
                    << ": (" << page.records[s].a << ","
                    << page.records[s].b << ","
                    << page.records[s].c << ")] ";
            }
            else {
                std::cout << "[@" << addr << " WOLNY->next=" << page.records[s].nextFree << "] ";
            }
        }
        std::cout << "\n";
    }
}
