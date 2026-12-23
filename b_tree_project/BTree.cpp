#include "BTree.h"
#include <iostream>
#include <iomanip>
#include <queue>

// Stores the index file name and sets up the buffer. DataFile lets us read a record once we know its address.
BTree::BTree(const std::string& indexPath, DataFile& df, int order, int bufCapacity)
    : filename(indexPath), header(order), dataFile(df), bufferCap(bufCapacity), accessCounter(0) {
    if (header.d < 1) header.d = 1;
    if (header.d > MAX_D) header.d = MAX_D;
    if (bufferCap < 2) bufferCap = 2; // At least two buffer frames
    buffer.resize(bufferCap);
}

// Flushes any modified pages and closes the index file.
BTree::~BTree() {
    if (file.is_open()) {
        IOStats dummy;
        flushAll(dummy);
        file.close();
    }
}

// Opens an existing index or creates an empty one. createNew = true overwrites the old contents.
void BTree::openOrCreate(bool createNew, int order) {
    if (file.is_open()) {
        file.close();
    }
    clearBuffer();

    if (order < 1) order = 1;
    if (order > MAX_D) order = MAX_D;

    if (createNew) {
        file.open(filename, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        header = BTreeHeader(order);
        writeHeader();
        return;
    }

    file.open(filename, std::ios::binary | std::ios::in | std::ios::out);
    if (!file.is_open()) {
        file.clear();
        file.open(filename, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        header = BTreeHeader(order);
        writeHeader();
    }
    else {
        readHeader();
    }
}

// Marks all frames empty and resets the LRU counter without writing pages.
void BTree::clearBuffer() {
    for (int i = 0; i < bufferCap; i++) {
        buffer[i].pageId = -1;
        buffer[i].dirty = false;
        buffer[i].lastUsed = 0;
    }
    accessCounter = 0;
}

// Flushes pending changes, then resizes the buffer.
void BTree::setBufferCapacity(int newCap, IOStats& stats) {
    if (newCap < 2) newCap = 2;
    flushAll(stats);
    clearBuffer();
    bufferCap = newCap;
    buffer.resize(bufferCap);
}

// Writes the index metadata at the start of the file, including the current root page.
void BTree::writeHeader() {
    file.clear();
    file.seekp(0, std::ios::beg);
    file.write(reinterpret_cast<const char*>(&header), sizeof(BTreeHeader));
    file.flush();
}

// Reads the index metadata into RAM. Uses a default header if the read fails.
void BTree::readHeader() {
    file.clear();
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(&header), sizeof(BTreeHeader));
    if (!file) {
        file.clear();
        header = BTreeHeader(DEFAULT_D);
    }
}

// Reads the whole node at the offset calculated from its page number and counts one index read.
void BTree::readPageFromDisk(int pageId, BTreePage& outPage, IOStats& stats) {
    std::streamoff offset = sizeof(BTreeHeader) + static_cast<std::streamoff>(pageId) * sizeof(BTreePage);
    file.clear();
    file.seekg(offset, std::ios::beg);
    file.read(reinterpret_cast<char*>(&outPage), sizeof(BTreePage));
    if (!file) {
        file.clear();
        outPage = BTreePage();
    }
    stats.indexReads++;
}

// Writes the whole node at its page offset and counts one index write.
void BTree::writePageToDisk(int pageId, const BTreePage& page, IOStats& stats) {
    std::streamoff offset = sizeof(BTreeHeader) + static_cast<std::streamoff>(pageId) * sizeof(BTreePage);
    file.clear();
    file.seekp(offset, std::ios::beg);
    file.write(reinterpret_cast<const char*>(&page), sizeof(BTreePage));
    file.flush();
    stats.indexWrites++;
}

// Picks an empty frame or the least recently used one. Writes a dirty page before eviction.
int BTree::selectVictimFrame(IOStats& stats) {
    // Look for an empty frame
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == -1) {
            return i;
        }
    }

    // Pick the least recently used frame (LRU)
    int victim = 0;
    for (int i = 1; i < bufferCap; i++) {
        if (buffer[i].lastUsed < buffer[victim].lastUsed) {
            victim = i;
        }
    }

    // Write the victim page to disk if it was modified
    if (buffer[victim].dirty) {
        writePageToDisk(buffer[victim].pageId, buffer[victim].page, stats);
        buffer[victim].dirty = false;
    }

    return victim;
}

// Copies the node from the buffer to outPage. Reads it from the file on a miss and updates lastUsed.
void BTree::fetchPage(int pageId, BTreePage& outPage, IOStats& stats) {
    accessCounter++;

    // Check whether the page is already in RAM
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == pageId) {
            buffer[i].lastUsed = accessCounter;
            outPage = buffer[i].page;
            return;
        }
    }

    // Buffer miss: read the page from disk
    int frameIdx = selectVictimFrame(stats);
    readPageFromDisk(pageId, buffer[frameIdx].page, stats);
    buffer[frameIdx].pageId = pageId;
    buffer[frameIdx].dirty = false;
    buffer[frameIdx].lastUsed = accessCounter;
    outPage = buffer[frameIdx].page;
}

// Puts the current version of the node in the buffer and marks it dirty.
void BTree::storePage(int pageId, const BTreePage& page, IOStats& stats) {
    accessCounter++;

    // If the page is already buffered, replace it and mark it dirty
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == pageId) {
            buffer[i].page = page;
            buffer[i].dirty = true;
            buffer[i].lastUsed = accessCounter;
            return;
        }
    }

    // If the page is missing, find a frame for it
    int frameIdx = selectVictimFrame(stats);
    buffer[frameIdx].pageId = pageId;
    buffer[frameIdx].page = page;
    buffer[frameIdx].dirty = true;
    buffer[frameIdx].lastUsed = accessCounter;
}

// Reuses a free index page or assigns the next page number. Returns the new node's page number.
int BTree::allocatePage(const BTreePage& initialPage, IOStats& stats) {
    int pageId;
    if (header.freeListHead != -1) {
        // Reuse a page from the free list
        pageId = header.freeListHead;
        BTreePage freeP;
        fetchPage(pageId, freeP, stats);
        header.freeListHead = freeP.nextFree;
    }
    else {
        // No free pages: allocate one at the end of the file
        pageId = header.totalPages++;
    }

    storePage(pageId, initialPage, stats);
    writeHeader();
    return pageId;
}

// Adds an unused index page to the front of the free list.
// For example, after merging two nodes into one.
void BTree::freePage(int pageId, IOStats& stats) {
    BTreePage emptyP;
    emptyP.m = 0;
    emptyP.parent = -1;
    emptyP.isLeaf = true;
    emptyP.nextFree = header.freeListHead;
    header.freeListHead = pageId;

    // Store the free page at this address
    storePage(pageId, emptyP, stats);
    writeHeader();
}

// Writes dirty pages, clears their flags, and writes the header.
void BTree::flushAll(IOStats& stats) {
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

// Searches one node. Returns the entry position on a hit, or the child/insertion position on a miss.
int BTree::searchInPage(const BTreePage& page, int key, bool& found) const {
    //  Binary search: left and right are positions in entries
    int left = 0;
    int right = page.m - 1;
    found = false;

    while (left <= right) {
        int mid = left + (right - left) / 2;
        if (page.entries[mid].key == key) {
            found = true;
            return mid;
        }
        else if (key < page.entries[mid].key) {
            right = mid - 1;
        }
        // The search key is larger, so skip the midpoint and everything to its left.
        else {
            left = mid + 1;
        }
    }
    // On a miss, left is the position of the first larger key and also the child index.
    return left;
}

// On a hit, returns the page, entry position, and data address.
// On a miss, keeps the last page and the position needed for insertion.
SearchResult BTree::search(int key, IOStats& stats) {
    SearchResult res;
    int s = header.rootPage;

    while (s != -1) {
        BTreePage page;
        fetchPage(s, page, stats);

        bool found = false;
        int pos = searchInPage(page, key, found);

        // Remember the last node visited, even if it does not contain the key.
        res.pageId = s;
        res.index = pos;

        if (found) {
            res.found = true;
            res.address = page.entries[pos].address;
            return res;
        }

        // Follow the selected child (-1 in a leaf)
        // pos is the array position. children[pos] is the page number in indeks.bin.
        s = page.children[pos];
    }

    res.found = false;
    return res;
}

// Finds the key in the index and passes the address to DataFile. The record goes into outRec.
bool BTree::readRecord(int key, DataRecord& outRec, IOStats& stats) {
    SearchResult res = search(key, stats);
    if (!res.found) {
        return false;
    }
    return dataFile.readRecord(res.address, outRec, stats);
}

// Fixes parent links for children that moved.
// Updates the parent links in the given child range, for example after a split or merge.
void BTree::updateChildrenParent(const BTreePage& page, int pageId, int fromIdx, int toIdx, IOStats& stats) {
    if (page.isLeaf) return;
    for (int i = fromIdx; i <= toIdx; i++) {
        int childId = page.children[i];
        if (childId != -1) {
            BTreePage childPage;
            fetchPage(childId, childPage, stats);
            if (childPage.parent != pageId) {
                childPage.parent = pageId;
                storePage(childId, childPage, stats);
            }
        }
    }
}

// Combine the entries from both pages with the separator and split them around the median.
// Collect the left entries, the parent separator, and the right entries. The median becomes the new separator.
// Redistribute the remaining entries and children between the same two pages. Copy the arrays first because input can refer to an output page.
void redistributePages(BTreePage& left, BTreePage& right, IndexEntry& separator,
    int leftCount, const IndexEntry* leftEntries, const int* leftChildren,
    int rightCount, const IndexEntry* rightEntries, const int* rightChildren) {
    IndexEntry entries[4 * MAX_D + 2];
    int children[4 * MAX_D + 3];

    for (int i = 0; i < leftCount; ++i) entries[i] = leftEntries[i];
    entries[leftCount] = separator;
    for (int i = 0; i < rightCount; ++i) entries[leftCount + 1 + i] = rightEntries[i];
    for (int i = 0; i <= leftCount; ++i) children[i] = leftChildren[i];
    for (int i = 0; i <= rightCount; ++i) children[leftCount + 1 + i] = rightChildren[i];

    // The separator position also divides the ordered child array.
    int total = leftCount + 1 + rightCount;
    int middle = total / 2;
    separator = entries[middle];
    left.m = middle;
    right.m = total - middle - 1;

    for (int i = 0; i < left.m; ++i) left.entries[i] = entries[i];
    for (int i = 0; i <= left.m; ++i) left.children[i] = children[i];
    for (int i = 0; i < right.m; ++i) right.entries[i] = entries[middle + 1 + i];
    for (int i = 0; i <= right.m; ++i) right.children[i] = children[middle + 1 + i];
}

// Look for an immediate sibling under the same parent with fewer than 2d entries.
// If there is room, redistribute the entries including the new entry and separator. Return false if a split is needed.
bool BTree::tryInsertCompensation(int currPageId, BTreePage& currPage,
    const IndexEntry& newEntry, int newRightChild, IOStats& stats) {
    if (currPage.parent == -1) {
        return false; // The root has no siblings
    }

    int d = header.d;
    int parentId = currPage.parent;
    BTreePage parentPage;
    fetchPage(parentId, parentPage, stats);

    // Find currPageId in the parent's child array
    int idx = -1;
    for (int i = 0; i <= parentPage.m; i++) {
        if (parentPage.children[i] == currPageId) {
            idx = i;
            break;
        }
    }
    if (idx == -1) return false;

    // Prepare a temporary array for the overflowing page (2d + 1 keys)
    std::vector<IndexEntry> overEntries(2 * d + 1);
    std::vector<int> overChildren(2 * d + 2);

    bool dummyFound = false;
    int insPos = searchInPage(currPage, newEntry.key, dummyFound);

    // Build the contents of the page with the new entry included
    for (int i = 0; i < insPos; i++) {
        overEntries[i] = currPage.entries[i];
        overChildren[i] = currPage.children[i];
    }
    overChildren[insPos] = currPage.children[insPos];
    overEntries[insPos] = newEntry;
    overChildren[insPos + 1] = newRightChild;
    for (int i = insPos; i < 2 * d; i++) {
        overEntries[i + 1] = currPage.entries[i];
        overChildren[i + 2] = currPage.children[i + 1];
    }

    // Check the left sibling first, then the right if the left is missing or full
    int siblingId = -1;
    bool siblingIsLeft = false;
    BTreePage siblingPage;

    if (idx > 0) {
        int leftId = parentPage.children[idx - 1];
        fetchPage(leftId, siblingPage, stats);
        if (siblingPage.m < 2 * d) {
            siblingId = leftId;
            siblingIsLeft = true;
        }
    }
    if (siblingId == -1 && idx < parentPage.m) {
        int rightId = parentPage.children[idx + 1];
        fetchPage(rightId, siblingPage, stats);
        if (siblingPage.m < 2 * d) {
            siblingId = rightId;
            siblingIsLeft = false;
        }
    }

    if (siblingId == -1) {
        return false; // No sibling has room, so redistribution is impossible
    }

    // Collect the keys and children from the left page, parent separator, and right page
    int sepIdx = siblingIsLeft ? idx - 1 : idx;
    BTreePage& leftTarget = siblingIsLeft ? siblingPage : currPage;
    BTreePage& rightTarget = siblingIsLeft ? currPage : siblingPage;
    int leftTargetId = siblingIsLeft ? siblingId : currPageId;
    int rightTargetId = siblingIsLeft ? currPageId : siblingId;

    if (siblingIsLeft) {
        redistributePages(leftTarget, rightTarget, parentPage.entries[sepIdx],
            siblingPage.m, siblingPage.entries, siblingPage.children,
            2 * d + 1, overEntries.data(), overChildren.data());
    } else {
        redistributePages(leftTarget, rightTarget, parentPage.entries[sepIdx],
            2 * d + 1, overEntries.data(), overChildren.data(),
            siblingPage.m, siblingPage.entries, siblingPage.children);
    }

    storePage(leftTargetId, leftTarget, stats);
    storePage(rightTargetId, rightTarget, stats);
    storePage(parentId, parentPage, stats);

    // For internal nodes, update the parent links in their children
    updateChildrenParent(leftTarget, leftTargetId, 0, leftTarget.m, stats);
    updateChildrenParent(rightTarget, rightTargetId, 0, rightTarget.m, stats);

    return true;
}

// Rejects duplicates, stores the record in the data file, and inserts the (key, address) pair in the index.
bool BTree::insert(const DataRecord& rec, IOStats& stats) {
    // Look up the key in the B-tree
    SearchResult res = search(rec.key, stats);
    if (res.found) {
        return false; // The key already exists
    }

    // Store the record in the data file and get its address
    int dataAddr = dataFile.insertRecord(rec, stats);

    // The tree is empty, so create the root
    if (header.rootPage == -1) {
        BTreePage root;
        root.m = 1;
        root.parent = -1;
        root.isLeaf = true;
        root.entries[0] = IndexEntry(rec.key, dataAddr);
        root.children[0] = -1;
        root.children[1] = -1;

        header.rootPage = allocatePage(root, stats);
        header.height = 1;
        header.keyCount = 1;
        writeHeader();
        return true;
    }

    // Insert the (key, address) pair starting at the leaf where search() ended
    int currPageId = res.pageId;
    IndexEntry insEntry(rec.key, dataAddr);
    // A new entry in a leaf has no child. After a split, carry the new right page here.
    int insRightChild = -1;
    int d = header.d;

    while (true) {
        BTreePage currPage;
        fetchPage(currPageId, currPage, stats);

        // Insert directly if the page has room (m < 2d)
        if (currPage.m < 2*d) {
            bool dummyFound = false;
            int pos = searchInPage(currPage, insEntry.key, dummyFound);

            // Make room for the entry and move the child links on its right.
            for (int i = currPage.m; i > pos; i--) {
                currPage.entries[i] = currPage.entries[i - 1];
                currPage.children[i + 1] = currPage.children[i];
            }
            currPage.entries[pos] = insEntry;
            currPage.children[pos + 1] = insRightChild;
            currPage.m++;

            storePage(currPageId, currPage, stats);
            if (!currPage.isLeaf && insRightChild != -1) {
                updateChildrenParent(currPage, currPageId, pos + 1, pos + 1, stats);
            }
            header.keyCount++;
            writeHeader();
            return true;
        }
 
        // Overflow (m == 2d): try redistribution with a sibling
        if (tryInsertCompensation(currPageId, currPage, insEntry, insRightChild, stats)) {
            header.keyCount++;
            writeHeader();
            return true;
        }

        // Redistribution failed: split the page
        // A node holds at most 2d entries on disk. Keep the extra entry in a temporary array.
        std::vector<IndexEntry> overEntries(2 * d + 1);
        std::vector<int> overChildren(2 * d + 2);

        bool dummyFound = false;
        int insPos = searchInPage(currPage, insEntry.key, dummyFound);

        // Put all entries into one temporary array
        for (int i = 0; i < insPos; i++) {
            overEntries[i] = currPage.entries[i];
            overChildren[i] = currPage.children[i];
        }
        overChildren[insPos] = currPage.children[insPos];
        overEntries[insPos] = insEntry;
        overChildren[insPos + 1] = insRightChild;
        for (int i = insPos; i < 2 * d; i++) {
            overEntries[i + 1] = currPage.entries[i];
            overChildren[i + 2] = currPage.children[i + 1];
        }

        // The middle entry (index d) goes to the parent
        int mid = d;
        IndexEntry midEntry = overEntries[mid];

        // Keep the left half on currPage
        currPage.m = d;
        for (int i = 0; i < d; i++) {
            currPage.entries[i] = overEntries[i];
            currPage.children[i] = overChildren[i];
        }
        currPage.children[d] = overChildren[d];

        // Put the right half on a new page
        BTreePage newPage;
        newPage.m = d;
        newPage.isLeaf = currPage.isLeaf;
        newPage.parent = currPage.parent;
        for (int i = 0; i < d; i++) {
            newPage.entries[i] = overEntries[mid + 1 + i];
            newPage.children[i] = overChildren[mid + 1 + i];
        }
        newPage.children[d] = overChildren[2 * d + 1];

        int newPageId = allocatePage(newPage, stats);

        // Update parent links for moved children if this is an internal node
        updateChildrenParent(currPage, currPageId, 0, currPage.m, stats);
        updateChildrenParent(newPage, newPageId, 0, newPage.m, stats);

        // If the old root split, create a new root and increase the height by one
        if (currPage.parent == -1) {
            BTreePage newRoot;
            newRoot.m = 1;
            newRoot.parent = -1;
            newRoot.isLeaf = false;
            newRoot.entries[0] = midEntry;
            newRoot.children[0] = currPageId;
            newRoot.children[1] = newPageId;

            int newRootId = allocatePage(newRoot, stats);
            currPage.parent = newRootId;
            newPage.parent = newRootId;

            storePage(currPageId, currPage, stats);
            storePage(newPageId, newPage, stats);

            // Future searches start at the new root.
            header.rootPage = newRootId;
            header.height++;
            header.keyCount++;
            writeHeader();
            return true;
        }

        // Store currPage and move up to its parent
        storePage(currPageId, currPage, stats);
        currPageId = currPage.parent;
        insEntry = midEntry;
        insRightChild = newPageId;
    }
}

// Finds the address by key and updates a, b, and c in the data file.
bool BTree::update(int key, int newA, int newB, int newC, IOStats& stats) {
    SearchResult res = search(key, stats);
    if (!res.found) {
        return false;
    }
    DataRecord rec(key, newA, newB, newC);
    return dataFile.updateRecord(res.address, rec, stats);
}

// Checks immediate siblings on underflow. A sibling needs more than d entries to share through the separator.
bool BTree::tryDeleteCompensation(int currPageId, BTreePage& currPage, IOStats& stats) {
    if (currPage.parent == -1) return false;

    int d = header.d;
    int parentId = currPage.parent;
    BTreePage parentPage;
    fetchPage(parentId, parentPage, stats);

    int idx = -1;
    for (int i = 0; i <= parentPage.m; i++) {
        if (parentPage.children[i] == currPageId) {
            idx = i;
            break;
        }
    }
    if (idx == -1) return false;

    // Look for a sibling with more than d keys
    int siblingId = -1;
    bool siblingIsLeft = false;
    BTreePage siblingPage;

    if (idx > 0) {
        int leftId = parentPage.children[idx - 1];
        fetchPage(leftId, siblingPage, stats);
        if (siblingPage.m > d) {
            siblingId = leftId;
            siblingIsLeft = true;
        }
    }
    if (siblingId == -1 && idx < parentPage.m) {
        int rightId = parentPage.children[idx + 1];
        fetchPage(rightId, siblingPage, stats);
        if (siblingPage.m > d) {
            siblingId = rightId;
            siblingIsLeft = false;
        }
    }

    if (siblingId == -1) {
        return false; // No sibling has a spare key, so redistribution is impossible
    }

    // Choose the pages and separator to pass to redistributePages()
    int sepIdx = siblingIsLeft ? idx - 1 : idx;
    BTreePage& leftTarget = siblingIsLeft ? siblingPage : currPage;
    BTreePage& rightTarget = siblingIsLeft ? currPage : siblingPage;
    int leftTargetId = siblingIsLeft ? siblingId : currPageId;
    int rightTargetId = siblingIsLeft ? currPageId : siblingId;

    redistributePages(leftTarget, rightTarget, parentPage.entries[sepIdx],
        leftTarget.m, leftTarget.entries, leftTarget.children,
        rightTarget.m, rightTarget.entries, rightTarget.children);

    storePage(leftTargetId, leftTarget, stats);
    storePage(rightTargetId, rightTarget, stats);
    storePage(parentId, parentPage, stats);

    updateChildrenParent(leftTarget, leftTargetId, 0, leftTarget.m, stats);
    updateChildrenParent(rightTarget, rightTargetId, 0, rightTarget.m, stats);

    return true;
}

// Merges two nodes with the parent separator. Removes the separator and the freed page's child link from the parent.
// Returns the parent page through nextParentId. The parent may now underflow.
void BTree::mergeWithSibling(int currPageId, BTreePage& currPage, int& nextParentId, IOStats& stats) {
    int parentId = currPage.parent;
    BTreePage parentPage;
    fetchPage(parentId, parentPage, stats);

    int idx = -1;
    for (int i = 0; i <= parentPage.m; i++) {
        if (parentPage.children[i] == currPageId) {
            idx = i;
            break;
        }
    }

    // Pick the left sibling if there is one, otherwise pick the right
    int leftId, rightId, sepIdx;
    BTreePage leftPage, rightPage;

    if (idx > 0) {
        sepIdx = idx - 1;
        leftId = parentPage.children[idx - 1];
        rightId = currPageId;
        fetchPage(leftId, leftPage, stats);
        rightPage = currPage;
    }
    else {
        sepIdx = idx;
        leftId = currPageId;
        rightId = parentPage.children[idx + 1];
        leftPage = currPage;
        fetchPage(rightId, rightPage, stats);
    }

    // Append the parent separator and everything from rightPage to leftPage
    int oldLeftM = leftPage.m;
    leftPage.entries[oldLeftM] = parentPage.entries[sepIdx];
    for (int i = 0; i < rightPage.m; i++) {
        leftPage.entries[oldLeftM + 1 + i] = rightPage.entries[i];
        leftPage.children[oldLeftM + 1 + i] = rightPage.children[i];
    }
    leftPage.children[oldLeftM + 1 + rightPage.m] = rightPage.children[rightPage.m];
    leftPage.m = oldLeftM + 1 + rightPage.m;

    // Remove the separator at sepIdx and the link to rightId from the parent
    for (int i = sepIdx; i < parentPage.m - 1; i++) {
        parentPage.entries[i] = parentPage.entries[i + 1];
        parentPage.children[i + 1] = parentPage.children[i + 2];
    }
    parentPage.m--;

    storePage(leftId, leftPage, stats);
    storePage(parentId, parentPage, stats);

    // Update parent links for children moved from rightPage
    updateChildrenParent(leftPage, leftId, oldLeftM + 1, leftPage.m, stats);

    // Return rightId to the free page list for reuse
    freePage(rightId, stats);

    nextParentId = parentId;
}

// Removes the index entry and frees the data slot. In an internal node, replaces the entry with its predecessor.
// Repairs underflow from the leaf upward. If the root becomes empty, its only child can take over.
bool BTree::remove(int key, IOStats& stats) {
    // Look up the key in the tree
    SearchResult res = search(key, stats);
    if (!res.found) {
        return false; // Key not found
    }

    // Keep the address of the record to free, even if its entry is replaced by the predecessor.
    int deletedDataAddr = res.address;
    int currPageId = res.pageId;
    BTreePage currPage;
    fetchPage(currPageId, currPage, stats);

    // For an internal key, use the largest key in the left subtree
    if (!currPage.isLeaf) {
        int leafId = currPage.children[res.index];
        BTreePage leafPage;
        fetchPage(leafId, leafPage, stats);

        while (!leafPage.isLeaf) {
            // Follow the rightmost child
            leafId = leafPage.children[leafPage.m];
            fetchPage(leafId, leafPage, stats);
        }

        // Replace the deleted entry with the leaf's last entry, then remove it from the leaf
        currPage.entries[res.index] = leafPage.entries[leafPage.m - 1];
        storePage(currPageId, currPage, stats);

        leafPage.m--;
        storePage(leafId, leafPage, stats);

        currPageId = leafId;
        currPage = leafPage;
    }
    else {
        // The key is in a leaf: remove it and shift later entries left
        for (int i = res.index; i < currPage.m - 1; i++) {
            currPage.entries[i] = currPage.entries[i + 1];
        }
        currPage.m--;
        storePage(currPageId, currPage, stats);
    }

    // Free the record's slot in the data file
    dataFile.removeRecord(deletedDataAddr, stats);
    header.keyCount--;

    // Repair the tree from the page that lost an entry
    int d = header.d;
    while (true) {
        if (currPageId == header.rootPage) {
            // Check whether the root became empty
            if (currPage.m == 0) {
                if (currPage.isLeaf) {
                    // The tree is now empty
                    freePage(currPageId, stats);
                    header.rootPage = -1;
                    header.height = 0;
                }
                else {
                    // The root is empty, so its only child becomes the new root
                    int newRootId = currPage.children[0];
                    BTreePage newRoot;
                    fetchPage(newRootId, newRoot, stats);
                    newRoot.parent = -1;
                    storePage(newRootId, newRoot, stats);

                    freePage(currPageId, stats);
                    header.rootPage = newRootId;
                    header.height--;
                }
            }
            writeHeader();
            return true;
        }

        // At least d keys means this page has no underflow
        if (currPage.m >= d) {
            writeHeader();
            return true;
        }

        // Underflow: try redistribution with a sibling
        if (tryDeleteCompensation(currPageId, currPage, stats)) {
            writeHeader();
            return true;
        }

        // Redistribution failed: merge the pages
        int nextParentId = -1;
        mergeWithSibling(currPageId, currPage, nextParentId, stats);

        // Move up to the parent
        currPageId = nextParentId;
        fetchPage(currPageId, currPage, stats);
    }
}

// Visits children and entries in order. Reads full records by address to print them in ascending key order.
void BTree::traverseInOrderRec(int pageId, IOStats& stats) {
    if (pageId == -1) return;

    BTreePage page;
    fetchPage(pageId, page, stats);

    for (int i = 0; i < page.m; i++) {
        if (!page.isLeaf) {
            traverseInOrderRec(page.children[i], stats);
        }
        DataRecord rec;
        if (dataFile.readRecord(page.entries[i].address, rec, stats)) {
            // Use a width of five characters for the next value (rec.key)
            std::cout << "  Klucz: " << std::setw(5) << rec.key
                << " | Dane: (" << rec.a << ", " << rec.b << ", " << rec.c << ")"
                << " | Adres w pliku danych: @" << page.entries[i].address << "\n";
        }
    }

    if (!page.isLeaf) {
        traverseInOrderRec(page.children[page.m], stats);
    }
}

// Checks for an empty index, then starts the in-order traversal at the root.
void BTree::printAllSorted(IOStats& stats) {
    std::cout << "\n--- PRZEGLADANIE PLIKU WG ROSNACEJ WARTOSCI KLUCZA ---\n";
    if (header.rootPage == -1) {
        std::cout << "(Drzewo jest puste)\n";
        return;
    }
    traverseInOrderRec(header.rootPage, stats);
}

// Gets a page for display from RAM or the file without changing LRU or command counters.
void BTree::peekPage(int pageId, BTreePage& outPage) {
    // Check the buffer first without changing LRU or counting I/O
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == pageId) {
            outPage = buffer[i].page;
            return;
        }
    }

    std::streamoff offset = sizeof(BTreeHeader) + static_cast<std::streamoff>(pageId) * sizeof(BTreePage);
    file.clear();
    file.seekg(offset, std::ios::beg);
    file.read(reinterpret_cast<char*>(&outPage), sizeof(BTreePage));
    if (!file) file.clear();
}

// Prints the node and its children recursively. Indentation shows the tree level.
void BTree::printSubtree(int pageId, int level) {
    if (pageId == -1) return;

    BTreePage page;
    peekPage(pageId, page);

    for (int i = 0; i < level; i++) std::cout << "    ";
    std::cout << "[Strona #" << pageId
        << (pageId == header.rootPage ? " (ROOT)" : (page.isLeaf ? " (LISC)" : " (WEW)"))
        << " | m=" << page.m
        << " | parent=" << page.parent << "]: ";

    std::cout << "p0=" << page.children[0] << " ";
    for (int i = 0; i < page.m; i++) {
        std::cout << "| (" << page.entries[i].key << ", @" << page.entries[i].address << ") "
            << "| p" << (i + 1) << "=" << page.children[i + 1] << " ";
    }
    std::cout << "\n";

    if (!page.isLeaf) {
        for (int i = 0; i <= page.m; i++) {
            printSubtree(page.children[i], level + 1);
        }
    }
}

// Shows index metadata, the tree structure, and the free page list when present.
void BTree::printTree() {
    std::cout << "\n--- STRUKTURA B-DRZEWA (" << filename << ") ---\n";
    std::cout << "Rzad d=" << header.d
        << " | Wysokosc h=" << header.height
        << " | Klucze=" << header.keyCount
        << " | Korzen=#" << header.rootPage
        << " | Strony ogolem=" << header.totalPages
        << " | Wolna lista=" << header.freeListHead << "\n";

    if (header.rootPage == -1) {
        std::cout << "(B-drzewo jest puste)\n";
        return;
    }

    printSubtree(header.rootPage, 0);

    // Print the free page list if there are any free pages
    if (header.freeListHead != -1) {
        std::cout << "Pula wolnych stron (do ponownego uzycia): ";
        int f = header.freeListHead;
        int guard = 0;
        while (f != -1 && guard < header.totalPages) {
            std::cout << "#" << f << " ";
            BTreePage fp;
            peekPage(f, fp);
            f = fp.nextFree;
            guard++;
        }
        std::cout << "\n";
    }
}
