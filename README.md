# B-Tree

A disk-backed B-tree in C++ that supports searching, inserting, deleting, and updating records. The program caches pages in RAM using least recently used (LRU) replacement, reuses space freed by deletions, and counts page transfers separately for the index and data files.

## Getting started

1. Open `b_tree_project.sln` in Visual Studio 2022 with the **Desktop development with C++** workload (MSVC v143).
2. Build the solution in **Debug | x64**.
3. From the repository directory, run the program in a separate working directory. With the current `CREATE_NEW_FILES = true` setting in `main.cpp`, the program resets `dane.bin` and `indeks.bin` at startup.

```powershell
$exe = (Resolve-Path .\x64\Debug\b_tree_project.exe).Path
$demo = (Resolve-Path .\examples\demo.txt).Path
New-Item -ItemType Directory -Force demo-run | Out-Null
Push-Location demo-run
& $exe --d 2 --buf 8 --file $demo
Pop-Location
```

Omit `--file` to enter commands interactively. The default order is `d = 2`. The index buffer has eight frames by default, and the data buffer has four. Each frame holds one page.

| Command | Action |
|---|---|
| `I 40 7 8 9` | Inserts key `40` with `a=7`, `b=8`, and `c=9` |
| `R 40` | Reads the record with key `40` |
| `U 40 1 2 3` | Updates the `a`, `b`, and `c` fields of record `40` |
| `D 40` | Deletes the record with key `40` |
| `P` / `V` | Lists records in key order / displays the structure of both files |
| `A` / `G 20` / `F file.txt` | Toggles automatic display / inserts random records / runs commands from a file |
| `C` / `H` / `Q` | Resets the database and prompts for settings / shows help / flushes the buffers and exits |

## How records are stored

```text
indeks.bin  [BTreeHeader]    [node #0] [node #1] [node #2] ...
dane.bin    [DataFileHeader] [page 0]  [page 1]  [page 2]  ...
                             @0–@3     @4–@7     @8–@11
```

- **`IndexEntry`** stores `(key, address)`. The entry `(40, @5)` points to the full record in slot `@5` of `dane.bin`.
- **`BTreePage`** stores one node. `m` counts the entries in use, `entries` holds the index entries, and `children` and `parent` hold page numbers `#` in `indeks.bin`. An internal node with `m` keys has `m + 1` children. The index header stores the root page number, tree height, and free page list head, among other fields.
- **`DataRecord`** holds `key`, `a`, `b`, `c`, `active`, and `nextFree`. A `DataPage` contains four slots. For `@5`, integer division gives page `5 / 4 = 1`, and the remainder `5 % 4 = 1` gives the second slot on that page.
- **`d`** is the order used by this implementation. A non-root node has between `d` and `2*d` keys, so with `d = 2` it has between two and four. The root of a nonempty tree may have just one key. `MAX_D` determines the physical array sizes in each page.

## Search and read — `R`

1. `BTree::search()` takes the root page number from the header and fetches that page.
2. `searchInPage()` uses binary search. On a hit, it returns the entry position. On a miss, it returns the position where the key would fit in the sorted entries, and `search()` follows `children[pos]`.
3. In a leaf, the child value `-1` ends the search. On a hit, `DataFile::readRecord()` reads the record directly from the slot address `@` stored in the index entry.

## Insertion — `I`

1. **Look up the key.** `insert()` searches the index and rejects the operation if the key already exists.
2. **Allocate a data slot.** `DataFile::insertRecord()` stores the full record and returns its address `@`. If the tree is empty, `insert()` creates a root that is also a leaf.
3. **Start at the leaf.** If the leaf has room, binary search finds the insertion position. The code shifts later entries right, inserts `(key, @address)`, and finishes.
4. **Page full? Try redistribution.** `tryInsertCompensation()` checks the immediate left sibling and then, if needed, the right sibling under the same parent. The sibling needs fewer than `2*d` entries. `redistributePages()` combines both pages' entries, the parent separator, and the new entry. The median replaces the separator, and the remaining entries go back into the two pages. A successful redistribution ends the operation.
5. **Redistribution failed? Split the page.** The temporary `overEntries` array holds `2*d + 1` entries. The left half stays on the original page, and the right half gets a page number from `allocatePage()`. The median and new right page number go into `insEntry` and `insRightChild`. The next loop iteration inserts them into the parent. If the root splits, the code creates a new root and increases the height.

```text
d = 2, insert 55 into the full right leaf, with room in the left sibling:
[10, 20] | 30 | [40, 50, 60, 70]   ->   [10, 20, 30, 40] | 50 | [55, 60, 70]

If the sibling has no room, split the full page:
[40, 50, 55, 60, 70]   ->   old #5 [40, 50] | promote 55 | new #7 [60, 70]
```

The parent already has the link to `#5`. The code inserts `55` at `entries[pos]` and puts the link to `#7` at `children[pos + 1]`. When internal nodes split or redistribute, the code moves the child links and updates `parent` in the affected children.

## Deletion — `D`

1. **Find the entry.** If the key is missing, `remove()` returns `false`. On a hit, it saves `deletedDataAddr`, the address of the record to free.
2. **Remove an entry from a leaf.** If the key is in a leaf, shift later entries left and decrement `m`. If it is in an internal node, find its predecessor by following the child to its left, then taking the rightmost child at each level until reaching a leaf. Copy that leaf's last entry over the deleted entry and decrement `m` in the leaf.
3. **Free the original data slot.** `DataFile::removeRecord()` frees `deletedDataAddr`. If `(30, @7)` replaced `(40, @4)` in the index, the slot returned to the free list is `@4`.
4. **Check for underflow.** Start at the leaf that lost an entry. If a non-root page still has `m >= d` keys, the operation finishes.
5. **Too few keys? Try redistribution.** `tryDeleteCompensation()` checks the immediate left sibling and then the right sibling under the same parent. A sibling can help if it has **more than `d`** keys. Redistribution balances the two pages and replaces the separator. Once it succeeds, the repair loop ends.
6. **Redistribution failed? Merge the nodes.** `mergeWithSibling()` picks the left sibling if one exists, otherwise the right. It keeps the page on the left of the separator and appends the separator and the right page's entries and child links. The parent loses the separator and its link to the right page. `freePage()` releases that page, and the next loop iteration checks the parent for underflow.
7. **Handle the root.** A root with at least one key is valid. If an empty root has one child, that child becomes the new root and the tree loses a level. If an empty root is a leaf, the code frees it and sets `rootPage = -1` and `height = 0`.

```text
Redistribution after deleting 10:
[20] | 30 | [40, 50, 60]      ->      [20, 30] | 40 | [50, 60]

Merge after deleting 20:
#0 [30] | 40 | #1 [50, 60]    ->      #0 [30, 40, 50, 60], #1 freed
```

## Update — `U`

1. `BTree::update()` finds the key and gets its address `@` from the index entry.
2. `DataFile::updateRecord()` fetches the data page for modification and replaces `a`, `b`, and `c` in the active record at that address.
3. The data page is marked `dirty` and waits to be written. For example, `U 40 7 8 9` assigns those three values to the record with key `40`.

## Reusing freed space

| File | List head in the header | Where `nextFree` is stored | Free / allocate |
|---|---|---|---|
| `dane.bin` | `firstFreeSlot` | `DataRecord` | `removeRecord()` / `insertRecord()` |
| `indeks.bin` | `freeListHead` | `BTreePage` | `freePage()` / `allocatePage()` |

1. **Free a slot or page.** Store the old list head in its `nextFree`, then point the header to the newly freed slot or page. If `@7` was free and you release `@4`, the list becomes `@4 → @7`. For a data slot, also set `active = false`.
2. **Reuse a slot or page.** Take the first number from the header. Before overwriting the old contents, read `nextFree` and make it the new list head. The next record takes `@4`, and the header now points to `@7`.
3. **Empty list (`-1`).** The data file takes the next address from `totalSlots`, and the index takes the next page number from `totalPages`.

Deleting a record frees one data slot `@`. An index page `#` goes on its free list when the entire node is no longer needed, for example after a merge or when a child takes over as root. Use `V` to see the reclaimed slots and pages.

## Buffers and I/O counts

- `fetchPage()` gets an index page through its buffer. `storePage()` puts the updated page into a frame and marks it `dirty`. Data operations that modify a page use `getPage(..., true)`.
- If every frame is occupied, LRU picks the page with the smallest `lastUsed` value. A dirty page is written before eviction. A read command can therefore count a write for a modification made by an earlier command.
- `Q` writes pages that are still dirty. The counters track index and data page transfers. Header writes and the diagnostic reads used by `V` are handled separately.

## Experiment

The [experiment script](eksperyment.py) compares `d = 2, 4, 8` for `N = 256, 1024, 4096` with eight index buffer frames. It repeats the test for `N = 4096` with 32 index frames. The data buffer has four frames in all runs. After loading `N` records, the script runs 128 commands of each type in order: `R`, `U`, `I`, and `D`. Each configuration is run three times with seeds `101`, `202`, and `303`. The final `P` checks the resulting key set. The script writes the measurements to `pomiary.csv`.

```powershell
python .\eksperyment.py .\x64\Debug\b_tree_project.exe
```

## Source files

- [`BTree.cpp`](b_tree_project/BTree.cpp) and [`BTree.h`](b_tree_project/BTree.h) — tree operations, the index buffer, and free index pages.
- [`DataFile.cpp`](b_tree_project/DataFile.cpp) and [`DataFile.h`](b_tree_project/DataFile.h) — records, data pages, the data buffer, and free slots.
- [`Common.h`](b_tree_project/Common.h) — `DataRecord`, `IndexEntry`, constants, and `IOStats`.
- [`main.cpp`](b_tree_project/main.cpp) — commands, startup options, and I/O reporting.
