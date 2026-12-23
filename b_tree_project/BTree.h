#ifndef BTREE_H
#define BTREE_H

#include "Common.h"
#include "DataFile.h"
#include <string>
#include <vector>
#include <fstream>

// B-tree index header stored at the start of the file
// INDEX.BIN
struct BTreeHeader {
    int rootPage;       // Root page number (-1 means the tree is empty)
    int height;         // Current tree height (0 for an empty tree)
    int d;              // B-tree order (min. d keys, max. 2*d keys per node)
    int totalPages;     // Total number of allocated index pages
    int freeListHead;   // Head of the free page list (-1 if empty)
    int keyCount;       // Number of keys in the tree

    // Creates the header for an empty index with the given tree order.
    BTreeHeader(int order = DEFAULT_D)
        : rootPage(-1), height(0), d(order), totalPages(0), freeListHead(-1), keyCount(0) {
    }
};

// One B-tree node
struct BTreePage {
    int m;                              // Number of keys currently on this page
    int parent;                         // Parent page number (-1 for the root)
    bool isLeaf;                        // Whether this node is a leaf
    int nextFree;                       // Next free page when this page is free
    IndexEntry entries[2 * MAX_D];      // Array of (key, data file address) pairs
    int children[2 * MAX_D + 1];        // Child page numbers (-1 means no child)

    // Creates an empty leaf. A value of -1 means no parent or child.
    BTreePage() : m(0), parent(-1), isLeaf(true), nextFree(-1) {
        for (int i = 0; i < 2 * MAX_D + 1; i++) {
            children[i] = -1;
        }
    }
};

// One RAM buffer frame for a B-tree page
struct BTreeBufferFrame {
    int pageId;
    BTreePage page;
    bool dirty;
    long long lastUsed;

    // Starts with an empty index buffer frame.
    BTreeBufferFrame() : pageId(-1), dirty(false), lastUsed(0) {}
};

// Result of a B-tree key lookup
struct SearchResult {
    bool found;         // Whether the key was found
    int pageId;         // Page containing the key, or the leaf where the search ended
    int index;          // Key position on the page, or the insertion position
    int address;        // Record address in the data file if found is true

    // Starts with no match and no data address.
    SearchResult() : found(false), pageId(-1), index(0), address(-1) {}
};

// Disk-backed B-tree with page buffering and reuse of free pages
class BTree {
private:
    std::string filename;
    std::fstream file;
    BTreeHeader header;
    DataFile& dataFile; // Main data file

    std::vector<BTreeBufferFrame> buffer;
    int bufferCap;
    long long accessCounter;

    // File and buffer operations
    void writeHeader();
    void readHeader();
    void readPageFromDisk(int pageId, BTreePage& outPage, IOStats& stats);
    void writePageToDisk(int pageId, const BTreePage& page, IOStats& stats);
    int selectVictimFrame(IOStats& stats);

    // Fetches a page through the RAM buffer
    void fetchPage(int pageId, BTreePage& outPage, IOStats& stats);

    // Stores a modified page in the RAM buffer and marks it dirty
    void storePage(int pageId, const BTreePage& page, IOStats& stats);

    // Allocates a page, checking freeListHead first
    int allocatePage(const BTreePage& initialPage, IOStats& stats);

    // Frees a page and adds it to the free list for reuse
    void freePage(int pageId, IOStats& stats);

    // --- B-tree helpers ---
    // Binary search within one page
    int searchInPage(const BTreePage& page, int key, bool& found) const;

    // Updates the parent field of children moved between nodes
    void updateChildrenParent(const BTreePage& page, int pageId, int fromIdx, int toIdx, IOStats& stats);

    // Redistribution on insertion (overflow)
    bool tryInsertCompensation(int currPageId, BTreePage& currPage,
        const IndexEntry& newEntry, int newRightChild,
        IOStats& stats);

    // Redistribution on deletion (underflow)
    bool tryDeleteCompensation(int currPageId, BTreePage& currPage, IOStats& stats);

    // Merges pages on deletion when redistribution fails
    void mergeWithSibling(int currPageId, BTreePage& currPage, int& nextParentId, IOStats& stats);

    // Recursively traverses the tree in ascending key order
    void traverseInOrderRec(int pageId, IOStats& stats);

    // Reads a page for diagnostics without counting I/O
    void peekPage(int pageId, BTreePage& outPage);

    // Prints the tree structure recursively
    void printSubtree(int pageId, int level);

public:
    BTree(const std::string& indexPath, DataFile& df, int order = DEFAULT_D, int bufCapacity = DEFAULT_IDX_BUF);
    ~BTree();

    // Creates an empty tree or opens an existing one
    void openOrCreate(bool createNew, int order = DEFAULT_D);

    // Searches for a key in the B-tree (algorithm from slide 8)
    SearchResult search(int key, IOStats& stats);

    // Reads the full data record for the given key
    bool readRecord(int key, DataRecord& outRec, IOStats& stats);

    // Inserts a record (slides 9-12: try redistribution, then split)
    // Returns false if the key already exists
    bool insert(const DataRecord& rec, IOStats& stats);

    // Updates a, b, and c for an existing key
    bool update(int key, int newA, int newB, int newC, IOStats& stats);

    // Deletes a record (slides 13-14: try redistribution, then merge)
    bool remove(int key, IOStats& stats);

    // Lists all records in key order
    void printAllSorted(IOStats& stats);

    // Prints the tree structure without counting I/O
    void printTree();

    // Flushes all modified buffer pages to disk
    void flushAll(IOStats& stats);

    void clearBuffer();

    // Getters for statistics and experiments
    // Returns the order d, which sets the node capacity.
    int getOrder() const { return header.d; }
    // Returns the number of levels in the tree.
    int getHeight() const { return header.height; }
    // Returns the total number of entries in the tree.
    int getKeyCount() const { return header.keyCount; }
    // Returns the number of allocated index pages, including free pages.
    int getTotalPages() const { return header.totalPages; }
    // Returns the first free index page, or -1.
    int getFreeListHead() const { return header.freeListHead; }
    // Returns the number of frames in the index buffer.
    int getBufferCapacity() const { return bufferCap; }
    void setBufferCapacity(int newCap, IOStats& stats);
};

#endif // BTREE_H
