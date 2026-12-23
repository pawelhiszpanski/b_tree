#include "BTree.h"
#include <iostream>
#include <iomanip>
#include <queue>

// Zapamietuje plik indeksu i przygotowuje ramki w RAM. Referencja do DataFile pozwala pobrac rekord po znalezieniu adresu.
BTree::BTree(const std::string& indexPath, DataFile& df, int order, int bufCapacity)
    : filename(indexPath), header(order), dataFile(df), bufferCap(bufCapacity), accessCounter(0) {
    if (header.d < 1) header.d = 1;
    if (header.d > MAX_D) header.d = MAX_D;
    if (bufferCap < 2) bufferCap = 2; // Minimum 2 ramki w buforze
    buffer.resize(bufferCap);
}

// Przy zamykaniu obiektu zapisuje pozostale zmienione strony i zamyka plik indeksu.
BTree::~BTree() {
    if (file.is_open()) {
        IOStats dummy;
        flushAll(dummy);
        file.close();
    }
}

// Otwiera istniejacy indeks lub tworzy pusty. createNew = true nadpisuje poprzednia zawartosc.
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

// Oznacza ramki jako puste i zeruje licznik LRU. Ta funkcja sama nie zapisuje stron.
void BTree::clearBuffer() {
    for (int i = 0; i < bufferCap; i++) {
        buffer[i].pageId = -1;
        buffer[i].dirty = false;
        buffer[i].lastUsed = 0;
    }
    accessCounter = 0;
}

// Zapisuje oczekujace zmiany, a potem przygotowuje bufor o nowej pojemnosci.
void BTree::setBufferCapacity(int newCap, IOStats& stats) {
    if (newCap < 2) newCap = 2;
    flushAll(stats);
    clearBuffer();
    bufferCap = newCap;
    buffer.resize(bufferCap);
}

// Zapisuje metadane indeksu na poczatku pliku, w tym aktualny numer korzenia.
void BTree::writeHeader() {
    file.clear();
    file.seekp(0, std::ios::beg);
    file.write(reinterpret_cast<const char*>(&header), sizeof(BTreeHeader));
    file.flush();
}

// Wczytuje metadane indeksu do RAM. Po nieudanym odczycie ustawia domyslny naglowek.
void BTree::readHeader() {
    file.clear();
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(&header), sizeof(BTreeHeader));
    if (!file) {
        file.clear();
        header = BTreeHeader(DEFAULT_D);
    }
}

// Odczytuje caly wezel spod pozycji wyliczonej z numeru strony i dolicza odczyt indeksu.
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

// Zapisuje caly wezel pod jego numerem strony i dolicza zapis indeksu.
void BTree::writePageToDisk(int pageId, const BTreePage& page, IOStats& stats) {
    std::streamoff offset = sizeof(BTreeHeader) + static_cast<std::streamoff>(pageId) * sizeof(BTreePage);
    file.clear();
    file.seekp(offset, std::ios::beg);
    file.write(reinterpret_cast<const char*>(&page), sizeof(BTreePage));
    file.flush();
    stats.indexWrites++;
}

// Zwraca numer wolnej ramki lub wybiera LRU. Zmieniona strone zapisuje przed wymiana.
int BTree::selectVictimFrame(IOStats& stats) {
    // Szukamy pustej ramki
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == -1) {
            return i;
        }
    }

    // Wybieramy najdawniej uzywana ramke (LRU)
    int victim = 0;
    for (int i = 1; i < bufferCap; i++) {
        if (buffer[i].lastUsed < buffer[victim].lastUsed) {
            victim = i;
        }
    }

    // Jesli ofiara byla zmodyfikowana, zapisujemy ja na dysk
    if (buffer[victim].dirty) {
        writePageToDisk(buffer[victim].pageId, buffer[victim].page, stats);
        buffer[victim].dirty = false;
    }

    return victim;
}

// Kopiuje wezel z bufora do outPage. Przy braku w RAM pobiera go z pliku i odswieza lastUsed.
void BTree::fetchPage(int pageId, BTreePage& outPage, IOStats& stats) {
    accessCounter++;

    // Sprawdzamy czy strona znajduje sie juz w buforze RAM
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == pageId) {
            buffer[i].lastUsed = accessCounter;
            outPage = buffer[i].page;
            return;
        }
    }

    // Brak w buforze - wczytujemy z dysku
    int frameIdx = selectVictimFrame(stats);
    readPageFromDisk(pageId, buffer[frameIdx].page, stats);
    buffer[frameIdx].pageId = pageId;
    buffer[frameIdx].dirty = false;
    buffer[frameIdx].lastUsed = accessCounter;
    outPage = buffer[frameIdx].page;
}

// Umieszcza aktualna wersje wezla w buforze RAM i oznacza DIRTY
void BTree::storePage(int pageId, const BTreePage& page, IOStats& stats) {
    accessCounter++;

    // Jesli strona jest w buforze, aktualizujemy ja i oznaczamy jako dirty
    for (int i = 0; i < bufferCap; i++) {
        if (buffer[i].pageId == pageId) {
            buffer[i].page = page;
            buffer[i].dirty = true;
            buffer[i].lastUsed = accessCounter;
            return;
        }
    }

    // Jesli nie ma jej juz w buforze to szukamy
    int frameIdx = selectVictimFrame(stats);
    buffer[frameIdx].pageId = pageId;
    buffer[frameIdx].page = page;
    buffer[frameIdx].dirty = true;
    buffer[frameIdx].lastUsed = accessCounter;
}

// Przydziela numer wolnej strony indeksu albo dopisuje kolejny numer. Zwraca numer nowego wezla.
int BTree::allocatePage(const BTreePage& initialPage, IOStats& stats) {
    int pageId;
    if (header.freeListHead != -1) {
        // Ponowne wykorzystanie zwolnionej strony z puli wolnych stron
        pageId = header.freeListHead;
        BTreePage freeP;
        fetchPage(pageId, freeP, stats);
        header.freeListHead = freeP.nextFree;
    }
    else {
        // Brak wolnych stron - przydzielamy nowa strone na koncu pliku
        pageId = header.totalPages++;
    }

    storePage(pageId, initialPage, stats);
    writeHeader();
    return pageId;
}

// Dolacza nieuzywana strone indeksu na poczatek listy stron do ponownego uzycia.
// np po scaleniu dwoch wezlow do jednego
void BTree::freePage(int pageId, IOStats& stats) {
    BTreePage emptyP;
    emptyP.m = 0;
    emptyP.parent = -1;
    emptyP.isLeaf = true;
    emptyP.nextFree = header.freeListHead;
    header.freeListHead = pageId;

    // umieszcza wolna strone pod tym adresem
    storePage(pageId, emptyP, stats);
    writeHeader();
}

// Zapisuje strony oznaczone dirty, czysci ich flagi i zapisuje naglowek.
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

// Szuka klucza w jednym wezle. Zwraca pozycje wpisu przy trafieniu lub pozycje dziecka/wstawienia przy braku klucza.
int BTree::searchInPage(const BTreePage& page, int key, bool& found) const {
    //  wyszukiwanie binarne (bisekcja) | left i right to pozycje w entries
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
        // Skoro szukany klucz jest wiekszy, pomijamy srodek i wszystko na lewo.
        else {
            left = mid + 1;
        }
    }
    // Jesli nie znaleziono to left wskazuje indeks pierwszego klucza wiekszego od key -> czyli indeks dziecka p_i
    return left;
}

// Zwraca strone i pozycje wpisu oraz adres danych przy trafieniu.
// Przy braku klucza zachowuje ostatnia strone i pozycje potrzebna przy wstawianiu.
SearchResult BTree::search(int key, IOStats& stats) {
    SearchResult res;
    int s = header.rootPage;

    while (s != -1) {
        BTreePage page;
        fetchPage(s, page, stats);

        bool found = false;
        int pos = searchInPage(page, key, found);

        // Zapamietujemy ostatni odwiedzony wezel, takze gdy klucza w nim nie ma.
        res.pageId = s;
        res.index = pos;

        if (found) {
            res.found = true;
            res.address = page.entries[pos].address;
            return res;
        }

        // Schodzimy do odpowiedniego dziecka (w lisciu bedzie to -1 = NIL)
        // pos wybiera pozycje w tablicy, a children[pos] podaje numer strony w indeks.bin.
        s = page.children[pos];
    }

    res.found = false;
    return res;
}

// Szuka klucza w indeksie, a znaleziony adres przekazuje do DataFile. Wynik trafia do outRec.
bool BTree::readRecord(int key, DataRecord& outRec, IOStats& stats) {
    SearchResult res = search(key, stats);
    if (!res.found) {
        return false;
    }
    return dataFile.readRecord(res.address, outRec, stats);
}

// poprawia pole parent w dzieciach ktore zmienily rodzica
// Poprawia numery rodzicow dzieci z podanego zakresu np. po podziale lub scaleniu wezla.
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

// Lacz wpisy obu stron z separatorem i rozdziel je wokol mediany.
// Zbiera wpisy lewego wezla, separator rodzica i wpisy prawego wezla. Mediana zostaje nowym separatorem.
// Pozostale wpisy i ich dzieci rozdziela miedzy te same dwie strony. Obie tablice sa najpierw kopiowane, bo wejscie moze wskazywac na strony wyjsciowe.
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

    // Pozycja separatora dzieli tez uporzadkowana tablice dzieci.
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

// Szukamy bezposredniego sasiada pod tym samym rodzicem, ktory ma mniej niz 2d wpisow.
// Jesli znajdziemy miejsce, rozdzielamy wpisy wraz z nowym wpisem i separatorem. false oznacza, ze trzeba wykonac podzial.
bool BTree::tryInsertCompensation(int currPageId, BTreePage& currPage,
    const IndexEntry& newEntry, int newRightChild, IOStats& stats) {
    if (currPage.parent == -1) {
        return false; // Korzen nie ma braci
    }

    int d = header.d;
    int parentId = currPage.parent;
    BTreePage parentPage;
    fetchPage(parentId, parentPage, stats);

    // Szukamy indeksu currPageId wsrod dzieci rodzica
    int idx = -1;
    for (int i = 0; i <= parentPage.m; i++) {
        if (parentPage.children[i] == currPageId) {
            idx = i;
            break;
        }
    }
    if (idx == -1) return false;

    // Przygotowujemy tymczasowa tablice dla przepe³nionej strony (2d + 1 kluczy)
    std::vector<IndexEntry> overEntries(2 * d + 1);
    std::vector<int> overChildren(2 * d + 2);

    bool dummyFound = false;
    int insPos = searchInPage(currPage, newEntry.key, dummyFound);

    // przygotowanie zawartosci jednej strony po dodaniu wpisu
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

    // Sprawdzamy lewego brata, a jesli pelny lub brak -> prawego brata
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
        return false; // Obaj bracia sa pelni -> kompensacja niemozliwa
    }

    // Zbieramy wszystkie klucze i dzieci: (lewa strona) + (klucz z rodzica) + (prawa strona)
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

    // Jesli to wezly wewnetrzne, aktualizujemy wskazniki parent u dzieci
    updateChildrenParent(leftTarget, leftTargetId, 0, leftTarget.m, stats);
    updateChildrenParent(rightTarget, rightTargetId, 0, rightTarget.m, stats);

    return true;
}

// Odrzuca duplikat, zapisuje rekord w pliku danych i wstawia pare (klucz, adres) do indeksu.
bool BTree::insert(const DataRecord& rec, IOStats& stats) {
    // Wyszukujemy klucz w B-drzewie
    SearchResult res = search(rec.key, stats);
    if (res.found) {
        return false; // klucz juz istnieje
    }

    // Zapisujemy rekord w pliku glownym i pobieramy jego adres
    int dataAddr = dataFile.insertRecord(rec, stats);

    // drzewo bylo puste -> tworzymy korzen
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

    // Wstawiamy (klucz, adres) zaczynajac od strony liscia, na ktorej zakonczono search()
    int currPageId = res.pageId;
    IndexEntry insEntry(rec.key, dataAddr);
    // Nowy wpis w lisciu nie ma dziecka. Po podziale przekazemy tu numer prawej strony.
    int insRightChild = -1;
    int d = header.d;

    while (true) {
        BTreePage currPage;
        fetchPage(currPageId, currPage, stats);

        // Jesli na stronie jest miejsce (m < 2d), wstawiamy bezposrednio
        if (currPage.m < 2*d) {
            bool dummyFound = false;
            int pos = searchInPage(currPage, insEntry.key, dummyFound);

            // Robimy miejsce na wpis i przesuwamy prawe odsylacze razem z wpisami.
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
 
        // OVERFLOW (m == 2d) -> KOMPENSACJA z sasiednim bratem
        if (tryInsertCompensation(currPageId, currPage, insEntry, insRightChild, stats)) {
            header.keyCount++;
            writeHeader();
            return true;
        }

        // Kompensacja niemozliwa -> Podzial strony (split)
        // Na dysku wezel ma najwyzej 2d wpisow. Dodatkowy wpis miesci sie chwilowo w tablicy roboczej.
        std::vector<IndexEntry> overEntries(2 * d + 1);
        std::vector<int> overChildren(2 * d + 2);

        bool dummyFound = false;
        int insPos = searchInPage(currPage, insEntry.key, dummyFound);

        // wszystko umieszcza sie w jednej tablicy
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

        // Srodkowy klucz (indeks d) wedruje do rodzica
        int mid = d;
        IndexEntry midEntry = overEntries[mid];

        // Lewa polowa zostaje na currPage
        currPage.m = d;
        for (int i = 0; i < d; i++) {
            currPage.entries[i] = overEntries[i];
            currPage.children[i] = overChildren[i];
        }
        currPage.children[d] = overChildren[d];

        // Prawa polowa trafia na nowa strone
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

        // Aktualizujemy rodzica przeniesionych dzieci (jesli to nie lisc)
        updateChildrenParent(currPage, currPageId, 0, currPage.m, stats);
        updateChildrenParent(newPage, newPageId, 0, newPage.m, stats);

        // Jesli podzielony zostal korzen, tworzymy nowy korzen (wysokosc drzewa rosnie o 1)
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

            // Od tej chwili search() zacznie od nowego korzenia.
            header.rootPage = newRootId;
            header.height++;
            header.keyCount++;
            writeHeader();
            return true;
        }

        // Zapisujemy currPage i przechodzimy do rodzica
        storePage(currPageId, currPage, stats);
        currPageId = currPage.parent;
        insEntry = midEntry;
        insRightChild = newPageId;
    }
}

// Wyszukuje adres po kluczu i zmienia a, b, c w pliku danych
bool BTree::update(int key, int newA, int newB, int newC, IOStats& stats) {
    SearchResult res = search(key, stats);
    if (!res.found) {
        return false;
    }
    DataRecord rec(key, newA, newB, newC);
    return dataFile.updateRecord(res.address, rec, stats);
}

// Przy niedomiarze sprawdza bezposrednich sasiadow. Sasiad musi miec wiecej niz d wpisow, aby oddac miejsce przez separator.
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

    // Szukamy brata, ktory ma wiecej niz d kluczy (moze oddac klucz)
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
        return false; // Zaden brat nie ma nadmiarowych kluczy -> kompensacja niemozliwa
    }

    // ustalenie przekazywanych parametrow dla redistributePages()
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

// Laczy dwa wezly wraz z separatorem rodzica. Usuwa z rodzica separator i odsylacz do zwolnionej strony.
// Zwraca przez nextParentId numer rodzica, ktory po scaleniu moze miec niedomiar.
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

    // Wybieramy lewego brata jesli istnieje, w przeciwnym razie prawego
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

    // Przenosimy klucz rozdzielajacy z rodzica oraz cala zawartosc rightPage na koniec leftPage
    int oldLeftM = leftPage.m;
    leftPage.entries[oldLeftM] = parentPage.entries[sepIdx];
    for (int i = 0; i < rightPage.m; i++) {
        leftPage.entries[oldLeftM + 1 + i] = rightPage.entries[i];
        leftPage.children[oldLeftM + 1 + i] = rightPage.children[i];
    }
    leftPage.children[oldLeftM + 1 + rightPage.m] = rightPage.children[rightPage.m];
    leftPage.m = oldLeftM + 1 + rightPage.m;

    // Usuwamy klucz sepIdx i wskaznik na rightId z rodzica
    for (int i = sepIdx; i < parentPage.m - 1; i++) {
        parentPage.entries[i] = parentPage.entries[i + 1];
        parentPage.children[i + 1] = parentPage.children[i + 2];
    }
    parentPage.m--;

    storePage(leftId, leftPage, stats);
    storePage(parentId, parentPage, stats);

    // Aktualizujemy parent u dzieci przeniesionych z rightPage
    updateChildrenParent(leftPage, leftId, oldLeftM + 1, leftPage.m, stats);

    // Zwalniamy strone rightId do puli wolnych stron (ponowne wykorzystanie!)
    freePage(rightId, stats);

    nextParentId = parentId;
}

// Usuwa wpis indeksu i zwalnia miejsce rekordu. W wezle wewnetrznym zastepuje wpis poprzednikiem z lewego poddrzewa.
// Niedomiar naprawia od liscia w gore. Jesli korzen opustoszeje, jego jedyne dziecko moze przejac role korzenia.
bool BTree::remove(int key, IOStats& stats) {
    // Wyszukujemy klucz w drzewie
    SearchResult res = search(key, stats);
    if (!res.found) {
        return false; // nie znaleziono
    }

    // Zwalniamy adres usuwanego rekordu, nawet jesli jego wpis zastapimy poprzednikiem.
    int deletedDataAddr = res.address;
    int currPageId = res.pageId;
    BTreePage currPage;
    fetchPage(currPageId, currPage, stats);

    // Jesli klucz nie jest na lisciu, zastepujemy go najwiekszym kluczem z lewego poddrzewa
    if (!currPage.isLeaf) {
        int leafId = currPage.children[res.index];
        BTreePage leafPage;
        fetchPage(leafId, leafPage, stats);

        while (!leafPage.isLeaf) {
            // wybiera ostatnie pelne dziecko
            leafId = leafPage.children[leafPage.m];
            fetchPage(leafId, leafPage, stats);
        }

        // Zastepujemy usuwany wpis ostatnim wpisem z liscia i usuwamy go z liscia
        currPage.entries[res.index] = leafPage.entries[leafPage.m - 1];
        storePage(currPageId, currPage, stats);

        leafPage.m--;
        storePage(leafId, leafPage, stats);

        currPageId = leafId;
        currPage = leafPage;
    }
    else {
        // Klucz jest bezposrednio w lisciu - usuwamy go i przesuwamy pozostale w lewo
        for (int i = res.index; i < currPage.m - 1; i++) {
            currPage.entries[i] = currPage.entries[i + 1];
        }
        currPage.m--;
        storePage(currPageId, currPage, stats);
    }

    // zwalniamy miejsce po rekordzie w pliku glownym
    dataFile.removeRecord(deletedDataAddr, stats);
    header.keyCount--;

    // naprawiamy drzewo od miejsca gdzie usunieto element
    int d = header.d;
    while (true) {
        if (currPageId == header.rootPage) {
            // jesli korzen stal sie pusty
            if (currPage.m == 0) {
                if (currPage.isLeaf) {
                    // Drzewo stalo sie calkowicie puste
                    freePage(currPageId, stats);
                    header.rootPage = -1;
                    header.height = 0;
                }
                else {
                    // korzen pusty a jedyne dziecko staje sie nowym korzeniem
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

        // Jesli strona ma co najmniej d kluczy nie ma niedomiaru
        if (currPage.m >= d) {
            writeHeader();
            return true;
        }

        // UNDERFLOW -> probujemy kompensacji z bratem
        if (tryDeleteCompensation(currPageId, currPage, stats)) {
            writeHeader();
            return true;
        }

        // Kompensacja niemozliwa -> merge
        int nextParentId = -1;
        mergeWithSibling(currPageId, currPage, nextParentId, stats);

        // Przechodzimy do rodzica
        currPageId = nextParentId;
        fetchPage(currPageId, currPage, stats);
    }
}

// Odwiedza na przemian dzieci i wpisy. Pobiera pelne rekordy po adresach, dzieki czemu klucze wychodza rosnaco.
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
            // szerokosc 5 znakow dla nastepnej wartosci (rec.key)
            std::cout << "  Klucz: " << std::setw(5) << rec.key
                << " | Dane: (" << rec.a << ", " << rec.b << ", " << rec.c << ")"
                << " | Adres w pliku danych: @" << page.entries[i].address << "\n";
        }
    }

    if (!page.isLeaf) {
        traverseInOrderRec(page.children[page.m], stats);
    }
}

// Sprawdza, czy indeks jest pusty, a nastepnie uruchamia uporzadkowany przeglad od korzenia.
void BTree::printAllSorted(IOStats& stats) {
    std::cout << "\n--- PRZEGLADANIE PLIKU WG ROSNACEJ WARTOSCI KLUCZA ---\n";
    if (header.rootPage == -1) {
        std::cout << "(Drzewo jest puste)\n";
        return;
    }
    traverseInOrderRec(header.rootPage, stats);
}

// Pobiera strone do podgladu z RAM albo z pliku, bez aktualizacji LRU i licznikow komendy.
void BTree::peekPage(int pageId, BTreePage& outPage) {
    // Sprawdzamy najpierw w buforze (bez zmiany LRU i bez zliczania I/O)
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

// Wypisuje wezel oraz jego dzieci rekurencyjnie. Wciecie pokazuje poziom drzewa.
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

// Pokazuje metadane indeksu, strukture drzewa i liste wolnych stron, jesli jest wyswietlana.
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

    // Wypisanie listy wolnych stron (jesli istnieja)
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
