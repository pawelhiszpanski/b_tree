#ifndef COMMON_H
#define COMMON_H

#include <iostream>
#include <fstream>
#include <string>
#include <vector>

const int DEFAULT_D = 2;          // Default B-tree order (min. d keys, max. 2*d keys per node)
const int MAX_D = 50;             // Largest supported order for experiments with higher d
const int DATA_PAGE_SIZE = 4;     // Number of data records per data page
const int DEFAULT_DATA_BUF = 4;   // Default number of RAM buffer pages for the data file
const int DEFAULT_IDX_BUF = 8;    // Default number of RAM buffer pages for the index (min. h + 1)

// One record stored in the main data file
// dane.bin
struct DataRecord {
    int key;        // Primary key (non-negative integer)
    int a, b, c;    // Data fields from assignment 1
    bool active;    // Whether the record is active (false for a freed slot)
    int nextFree;   // Next free slot when active is false (-1 marks the end of the list)

    DataRecord() : key(-1), a(0), b(0), c(0), active(false), nextFree(-1) {}
    DataRecord(int k, int va, int vb, int vc)
        : key(k), a(va), b(vb), c(vc), active(true), nextFree(-1) {
    }
};

// One B-tree index entry: a (key, record address) pair
// indeks.bin
struct IndexEntry {
    int key;        // Record key
    int address;    // Slot number in the data file

    IndexEntry() : key(0), address(-1) {}
    IndexEntry(int k, int addr) : key(k), address(addr) {}
};

// Disk I/O counters for whole-page reads and writes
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
