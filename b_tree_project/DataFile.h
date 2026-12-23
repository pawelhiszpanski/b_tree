#ifndef DATA_FILE_H
#define DATA_FILE_H

#include "Common.h"
#include <string>
#include <vector>
#include <fstream>

// Main data file header stored at the start of the file
struct DataFileHeader {
    int totalSlots;      // Total number of allocated slots, active and free
    int activeCount;     // Number of active records
    int firstFreeSlot;   // Address of the first free slot (-1 if none)

    // Starts with an empty data file and no allocated slots.
    DataFileHeader() : totalSlots(0), activeCount(0), firstFreeSlot(-1) {}
};

// One page in the data file
struct DataPage {
    DataRecord records[DATA_PAGE_SIZE];
};

// One RAM buffer frame for a data page
struct DataBufferFrame {
    int pageId;          // Page number (-1 means an empty frame)
    DataPage page;       // Page contents
    bool dirty;          // Whether the modified page needs to be written to disk
    long long lastUsed;  // Last access counter value used by LRU

    // Starts with an empty frame for one data page.
    DataBufferFrame() : pageId(-1), dirty(false), lastUsed(0) {}
};

// Manages the data file, page buffering, and the free slot list
class DataFile {
private:
    std::string filename;
    std::fstream file;
    DataFileHeader header;

    std::vector<DataBufferFrame> buffer; // Page buffer in RAM
    int bufferCap;                       // Maximum number of pages in the buffer
    long long accessCounter;             // Access counter for LRU page replacement

    // Reads a page from disk
    void readPageFromDisk(int pageId, DataPage& outPage, IOStats& stats);

    // Writes a page to disk
    void writePageToDisk(int pageId, const DataPage& page, IOStats& stats);

    // Writes the header at the start of the file
    void writeHeader();

    // Reads the header from the start of the file
    void readHeader();

    // Returns a pointer to the buffered page, loading it with LRU replacement on a miss
    DataPage* getPage(int pageId, IOStats& stats, bool markDirty);

    // Finds an empty frame or the least recently used one
    int selectVictimFrame(IOStats& stats);

public:
    DataFile(const std::string& path, int bufCapacity = DEFAULT_DATA_BUF);
    ~DataFile();

    // Opens the data file or creates an empty one
    void openOrCreate(bool createNew);

    // Inserts a record and returns its slot address in the data file
    // Reuses a slot from the free list when possible
    int insertRecord(const DataRecord& rec, IOStats& stats);

    // Reads the record at the given address
    bool readRecord(int address, DataRecord& outRec, IOStats& stats);

    // Updates a, b, and c of the record at the given address
    bool updateRecord(int address, const DataRecord& newRec, IOStats& stats);

    // Marks a record inactive and adds its slot to the free list
    bool removeRecord(int address, IOStats& stats);

    // Flushes all modified buffer pages to disk
    void flushAll(IOStats& stats);

    // Clears the buffer without writing, for use when resetting the file
    void clearBuffer();

    // Returns data file statistics
    // Returns the number of active records.
    int getActiveCount() const { return header.activeCount; }
    // Returns the number of allocated slots, including freed slots.
    int getTotalSlots() const { return header.totalSlots; }
    int getTotalPages() const;
    // Returns the first reusable slot address, or -1.
    int getFirstFreeSlot() const { return header.firstFreeSlot; }

    // Prints the data file contents without counting I/O
    void printContents();
};

#endif // DATA_FILE_H
