#include "DataFile.h"
#include <iostream>
#include <iomanip>

// Sets up the data page buffer with at least one frame and stores the file name.
DataFile::DataFile(const std::string& path, int bufCapacity)
    : filename(path), bufferCap(bufCapacity), accessCounter(0) {
    if (bufferCap < 1) bufferCap = 1;
    buffer.resize(bufferCap);
}

// Flushes pending changes and closes the open data file.
DataFile::~DataFile() {
    if (file.is_open()) {
        // Flush any dirty pages from the buffer on close
        IOStats dummy;
        flushAll(dummy);
        file.close();
    }
}

// Opens the data file and reads its header, or creates an empty file. createNew = true overwrites the old database.
void DataFile::openOrCreate(bool createNew) {
    if (file.is_open()) {
        file.close();
    }
    clearBuffer();

    if (createNew) {
        // Create an empty binary file and write its initial header
        file.open(filename, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        header = DataFileHeader();
        writeHeader();
        return;
    }

    // Try to open the existing file
    file.open(filename, std::ios::binary | std::ios::in | std::ios::out);
    if (!file.is_open()) {
        // Create a file if it does not exist
        file.clear();
        file.open(filename, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        header = DataFileHeader();
        writeHeader();
    }
    else {
        readHeader();
    }
}

// Marks all frames empty and resets the LRU counter without writing pages.
void DataFile::clearBuffer() {
    for (int i = 0; i < bufferCap; i++) {
        buffer[i].pageId = -1;
        buffer[i].dirty = false;
        buffer[i].lastUsed = 0;
    }
    accessCounter = 0;
}

// Writes the record counts and the first free slot at the start of the file.
void DataFile::writeHeader() {
    file.clear();
    file.seekp(0, std::ios::beg);       // Set the write position
    file.write(reinterpret_cast<const char*>(&header), sizeof(DataFileHeader));
    file.flush();
}

// Reads the header from the start of the file. Uses a default header if the read fails.
void DataFile::readHeader() {
    file.clear();
    file.seekg(0, std::ios::beg);       // Set the read position
    file.read(reinterpret_cast<char*>(&header), sizeof(DataFileHeader));
    if (!file) {
        file.clear();
        header = DataFileHeader();
    }
}

// Reads a page with four record slots and counts one data read.
void DataFile::readPageFromDisk(int pageId, DataPage& outPage, IOStats& stats) {
    // The file starts with the header, followed by the data pages
    std::streamoff offset = sizeof(DataFileHeader) + static_cast<std::streamoff>(pageId) * sizeof(DataPage);
    file.clear();
    file.seekg(offset, std::ios::beg);
    file.read(reinterpret_cast<char*>(&outPage), sizeof(DataPage));

    if (!file) {
        // Use an empty page if it has not been written to disk yet, for example a new page at the end
        file.clear();
        outPage = DataPage();
    }
    stats.dataReads++;
}

// Writes all slots on one page and counts one data write.
void DataFile::writePageToDisk(int pageId, const DataPage& page, IOStats& stats) {
    std::streamoff offset = sizeof(DataFileHeader) + static_cast<std::streamoff>(pageId) * sizeof(DataPage);
    file.clear();
    file.seekp(offset, std::ios::beg);
    file.write(reinterpret_cast<const char*>(&page), sizeof(DataPage));
    file.flush();
    stats.dataWrites++;
}

// Picks an empty or least recently used frame. Writes a dirty page before replacing it.
int DataFile::selectVictimFrame(IOStats& stats) {
    // Look for an empty buffer frame
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == -1) {
            return i;
        }
    }

    // If every frame is used, choose the least recently used one (LRU)
    int victim = 0;
    for (int i = 1; i < bufferCap; i++) {
        if (buffer[i].lastUsed < buffer[victim].lastUsed) {
            victim = i;
        }
    }

    // Write the victim page to disk before replacing it if it is dirty
    if (buffer[victim].dirty) {
        writePageToDisk(buffer[victim].pageId, buffer[victim].page, stats);
        buffer[victim].dirty = false;
    }

    return victim;
}

// Returns a pointer to the buffered page. Loads it on a miss. markDirty flags it for a later write.
DataPage* DataFile::getPage(int pageId, IOStats& stats, bool markDirty) {
    // Every page access updates LRU, including a buffer hit.
    accessCounter++;

    // Check if the page is already in the buffer
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == pageId) {
            buffer[i].lastUsed = accessCounter;
            if (markDirty) buffer[i].dirty = true;
            return &buffer[i].page;
        }
    }

    // Buffer miss: find a frame and read the page from disk
    int frameIdx = selectVictimFrame(stats);
    readPageFromDisk(pageId, buffer[frameIdx].page, stats);
    buffer[frameIdx].pageId = pageId;
    buffer[frameIdx].dirty = markDirty;
    buffer[frameIdx].lastUsed = accessCounter;

    return &buffer[frameIdx].page;
}

// Takes a slot from the free list first. If the list is empty, appends at the end of the file.
// Returns the slot number that BTree stores alongside the key.
int DataFile::insertRecord(const DataRecord& rec, IOStats& stats) {
    int address;

    if (header.firstFreeSlot != -1) {
        // Reuse a slot freed by deletion
        address = header.firstFreeSlot;
        int pageId = address / DATA_PAGE_SIZE;
        int slot = address % DATA_PAGE_SIZE;

        DataPage* page = getPage(pageId, stats, true);
        // Read the next free slot and make it the new head of the free list
        header.firstFreeSlot = page->records[slot].nextFree;
        page->records[slot] = rec;
        page->records[slot].active = true;
        page->records[slot].nextFree = -1;
    }
    else {
        // No free slots: append at the end of the file
        address = header.totalSlots;
        int pageId = address / DATA_PAGE_SIZE;
        int slot = address % DATA_PAGE_SIZE;

        DataPage* page = nullptr;
        if (slot == 0) {
            // First record on a new page, so there is no page to read from disk
            // Reserve a buffer frame for the new empty page.
            accessCounter++;
            int frameIdx = selectVictimFrame(stats);
            buffer[frameIdx].page = DataPage();
            buffer[frameIdx].pageId = pageId;
            buffer[frameIdx].dirty = true;
            buffer[frameIdx].lastUsed = accessCounter;
            page = &buffer[frameIdx].page;
        }
        else {
            // The page already exists and has room, so fetch it through the buffer
            page = getPage(pageId, stats, true);
        }

        page->records[slot] = rec;
        page->records[slot].active = true;
        page->records[slot].nextFree = -1;
        header.totalSlots++;
    }

    // Reusing a slot only increases the active record count.
    header.activeCount++;
    writeHeader();
    return address;
}

// Calculates the page and slot from the address. Copies an active record to outRec or returns false.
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

// Updates only a, b, and c of an active record.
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

    // Update the data fields while keeping the key and active flag
    page->records[slot].a = newRec.a;
    page->records[slot].b = newRec.b;
    page->records[slot].c = newRec.c;
    return true;
}

// Marks the record inactive and adds its address to the front of the free list.
bool DataFile::removeRecord(int address, IOStats& stats) {
    if (address < 0 || address >= header.totalSlots) {
        return false;
    }
    int pageId = address / DATA_PAGE_SIZE;
    int slot = address % DATA_PAGE_SIZE;

    DataPage* page = getPage(pageId, stats, true);
    // The slot is already free
    if (!page->records[slot].active) {
        return false;
    }

    // Mark the slot free and add it to the front of the free list
    page->records[slot].active = false;
    page->records[slot].nextFree = header.firstFreeSlot;
    header.firstFreeSlot = address;
    // The slot still exists, so it remains counted in totalSlots
    header.activeCount--;
    writeHeader();
    return true;
}

// Writes all dirty pages, clears their flags, and writes the header.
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

// Divide the allocated slot count by four and round up
// Returns the number of pages needed for all allocated slots, including freed slots.
int DataFile::getTotalPages() const {
    if (header.totalSlots == 0) return 0;
    return (header.totalSlots + DATA_PAGE_SIZE - 1) / DATA_PAGE_SIZE;
}

// Prints data pages in file order, showing active records, free slots, and unallocated slots.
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
        // The temporary display copy does not use an LRU frame.
        DataPage page;
        bool inBuffer = false;

        // Check the buffer first without changing LRU or counting I/O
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
