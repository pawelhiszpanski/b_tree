# B-Tree

Dyskowe B-drzewo w C++ z wyszukiwaniem, wstawianiem, usuwaniem i aktualizacją rekordów. Program buforuje strony w RAM według LRU, odzyskuje miejsce po usunięciu i liczy transfery stron osobno dla indeksu i danych.

## Uruchomienie

1. Otwórz `b_tree_project.sln` w Visual Studio 2022 z zainstalowanymi narzędziami **Desktop development with C++** (MSVC v143).
2. Zbuduj rozwiązanie w konfiguracji **Debug | x64**.
3. Z katalogu repozytorium uruchom program w osobnym katalogu roboczym. Bieżące ustawienie `CREATE_NEW_FILES = true` w `main.cpp` zeruje `dane.bin` i `indeks.bin` przy starcie.

```powershell
$exe = (Resolve-Path .\x64\Debug\b_tree_project.exe).Path
$demo = (Resolve-Path .\examples\demo.txt).Path
New-Item -ItemType Directory -Force demo-run | Out-Null
Push-Location demo-run
& $exe --d 2 --buf 8 --file $demo
Pop-Location
```

Bez `--file` program działa interaktywnie. Domyślne `d` to `2`, bufor indeksu ma `8` ramek, a bufor danych `4`. Każda ramka mieści jedną stronę.

| Polecenie | Działanie |
|---|---|
| `I 40 7 8 9` | Wstawia klucz `40` i wartości `a=7`, `b=8`, `c=9` |
| `R 40` | Odczytuje rekord o kluczu `40` |
| `U 40 1 2 3` | Zmienia wartości `a`, `b`, `c` rekordu `40` |
| `D 40` | Usuwa rekord o kluczu `40` |
| `P` / `V` | Wypisuje rekordy według klucza / pokazuje strukturę obu plików |
| `A` / `G 20` / `F plik.txt` | Przełącza automatyczny podgląd / dodaje losowe rekordy / wykonuje polecenia z pliku |
| `C` / `H` / `Q` | Czyści bazę i pozwala zmienić parametry / pokazuje pomoc / zapisuje bufory i kończy |

## Jak są zapisane rekordy

```text
indeks.bin  [BTreeHeader]    [węzeł #0] [węzeł #1] [węzeł #2] ...
dane.bin    [DataFileHeader] [strona 0] [strona 1] [strona 2] ...
                             @0–@3      @4–@7      @8–@11
```

- **`IndexEntry`** to `(key, address)`. Wpis `(40, @5)` mówi, że pełny rekord leży w `dane.bin` pod `@5`.
- **`BTreePage`** to cały węzeł. `m` liczy używane wpisy, `entries` trzyma wpisy indeksu, a `children` i `parent` wskazują numery stron `#` w `indeks.bin`. Węzeł wewnętrzny z `m` kluczami ma `m + 1` dzieci. Nagłówek trzyma m.in. numer korzenia, wysokość i początek listy wolnych stron.
- **`DataRecord`** zawiera `key`, `a`, `b`, `c`, `active` i `nextFree`. Strona `DataPage` ma cztery sloty. Dla `@5` strona to `5 / 4 = 1`, a pozycja to `5 % 4 = 1`, czyli drugi slot strony nr 1.
- **`d`** jest parametrem drzewa. Zwykły węzeł ma od `d` do `2*d` kluczy, czyli od 2 do 4 dla `d = 2`. Korzeń niepustego drzewa może mieć jeden klucz. Stałe `MAX_D` określa rozmiar tablic w strukturze strony.

## Odczyt — `R`

1. `BTree::search()` bierze numer korzenia z nagłówka i pobiera jego stronę.
2. `searchInPage()` robi bisekcję. Gdy znajdzie klucz, zwraca pozycję wpisu. Przy braku klucza zwraca pozycję, pod którą klucz pasowałby w posortowanej tablicy, a `search()` wybiera `children[pos]`.
3. W liściu odsyłacz `-1` kończy szukanie. Przy trafieniu `DataFile::readRecord()` pobiera rekord bezpośrednio z adresu `@` odczytanego z indeksu.

## Wstawianie — `I`

1. **Sprawdź klucz.** `insert()` wyszukuje go w indeksie. Wykryty duplikat kończy operację.
2. **Przydziel slot danych.** `DataFile::insertRecord()` umieszcza pełny rekord w slocie i zwraca jego adres `@`. W pustym drzewie `insert()` tworzy pierwszy korzeń, który jest liściem.
3. **Zacznij od liścia.** Jeśli jest miejsce, bisekcja wyznacza pozycję. Kod przesuwa późniejsze wpisy w prawo, wstawia parę `(klucz, @adres)` i kończy.
4. **Pełna strona? Spróbuj kompensacji.** `tryInsertCompensation()` sprawdza lewego, potem prawego bezpośredniego sąsiada pod tym samym rodzicem. Sąsiad musi mieć mniej niż `2*d` wpisów. `redistributePages()` łączy wpisy obu stron z separatorem rodzica, uwzględniając nowy wpis. Środek trafia do rodzica jako separator, pozostałe wpisy wracają do dwóch stron. Udana kompensacja kończy operację.
5. **Kompensacja się nie udała? Podziel stronę.** W tablicy roboczej `overEntries` jest `2*d + 1` wpisów. Lewa połowa zostaje na starej stronie, prawa dostaje numer z `allocatePage()`. Mediana i numer prawej strony trafiają do `insEntry` i `insRightChild`. Kolejny obrót pętli próbuje wstawić je do rodzica. Jeśli podzielono korzeń, kod tworzy nowy korzeń i zwiększa wysokość.

```text
d = 2, dodajemy 55 do pełnego prawego liścia, sąsiad ma miejsce:
[10, 20] | 30 | [40, 50, 60, 70]   →   [10, 20, 30, 40] | 50 | [55, 60, 70]

Gdy sąsiad nie ma miejsca, pełna strona się dzieli:
[40, 50, 55, 60, 70]   →   stara #5 [40, 50] | 55 w górę | nowa #7 [60, 70]
```

Rodzic ma już odsyłacz do `#5`. Za wpisem `55` kod dopisuje `#7` do `children[pos + 1]`. Przy podziale lub kompensacji węzłów wewnętrznych kod rozdziela też odsyłacze do dzieci i aktualizuje ich `parent`.

## Usuwanie — `D`

1. **Znajdź wpis.** Przy braku klucza `remove()` zwraca `false`. Przy trafieniu zapamiętuje `deletedDataAddr`, czyli adres rekordu do zwolnienia.
2. **Usuń wpis z liścia.** Jeśli klucz jest w liściu, przesuń pozostałe wpisy w lewo i zmniejsz `m`. Jeśli klucz jest w węźle wewnętrznym, wybierz jego poprzednika. Od usuwanego wpisu zejdź raz w lewo, potem wybieraj skrajnie prawe dziecko `children[m]` aż do liścia. Przenieś ostatnią parę z liścia w miejsce usuwanego wpisu i zmniejsz `m` w tym liściu.
3. **Zwolnij pierwotny slot danych.** `DataFile::removeRecord()` zwalnia `deletedDataAddr`. Przy podmianie `(40, @4)` na `(30, @7)` do puli trafia `@4`.
4. **Sprawdź niedobór.** Naprawa zaczyna w liściu, z którego ubył wpis. Jeśli zwykła strona ma `m >= d`, operacja się kończy.
5. **Za mało kluczy? Spróbuj kompensacji.** `tryDeleteCompensation()` sprawdza lewego, potem prawego sąsiada pod tym samym rodzicem. Sąsiad może pomóc, jeśli ma **więcej niż `d`** kluczy. Redystrybucja aktualizuje separator i naprawia obie strony. Po udanej kompensacji pętla kończy pracę.
6. **Kompensacja się nie udała? Scal węzły.** `mergeWithSibling()` preferuje lewego sąsiada, jeśli istnieje. Zawsze zachowuje stronę leżącą po lewej od separatora. Dokłada do niej separator i wpisy po prawej. Z rodzica usuwa separator i odsyłacz do prawej strony, którą zwalnia przez `freePage()`. Kolejny obrót pętli sprawdza rodzica.
7. **Obsłuż korzeń.** Korzeń z co najmniej jednym kluczem pozwala zakończyć naprawę. Gdy pusty korzeń ma jedno dziecko, dziecko przejmuje jego rolę i wysokość maleje. Gdy pusty korzeń jest liściem, kod zwalnia go i ustawia `rootPage = -1` oraz `height = 0`.

```text
Kompensacja po usunięciu 10:
[20] | 30 | [40, 50, 60]      →      [20, 30] | 40 | [50, 60]

Scalenie po usunięciu 20:
#0 [30] | 40 | #1 [50, 60]    →      #0 [30, 40, 50, 60], #1 wolna
```

## Aktualizacja — `U`

1. `BTree::update()` szuka klucza i pobiera adres `@` z wpisu indeksu.
2. `DataFile::updateRecord()` pobiera stronę do modyfikacji i zmienia pola `a`, `b`, `c` w aktywnym rekordzie pod tym adresem.
3. Strona danych ma `dirty = true` i czeka na zapis. Przykładowo `U 40 7 8 9` przypisuje te trzy wartości rekordowi wskazanemu przez klucz `40`.

## Odzyskiwanie miejsca

| Plik | Początek listy w nagłówku | Gdzie jest `nextFree` | Zwalnianie / przydzielanie |
|---|---|---|---|
| `dane.bin` | `firstFreeSlot` | w `DataRecord` | `removeRecord()` / `insertRecord()` |
| `indeks.bin` | `freeListHead` | w `BTreePage` | `freePage()` / `allocatePage()` |

1. **Zwalniasz miejsce.** W jego `nextFree` zapisujesz dotychczasowy początek listy. Potem aktualizujesz nagłówek. Jeśli `@7` było wolne i zwalniasz `@4`, powstaje `@4 → @7`. W danych ustawiasz też `active = false`.
2. **Przydzielasz miejsce.** Bierzesz pierwszy numer z nagłówka. Przed nadpisaniem odczytujesz `nextFree` i przesuwasz początek listy. Kolejny rekord zajmuje `@4`, a nagłówek wskazuje `@7`.
3. **Lista pusta (`-1`).** Dane przydzielają kolejny adres z `totalSlots`, a indeks kolejną stronę z `totalPages`.

Usunięcie rekordu zwalnia jeden slot `@`. Strona `#` trafia do swojej listy, gdy cały węzeł przestaje być potrzebny, np. po scaleniu lub zmianie korzenia. Odzyskane miejsce można zobaczyć poleceniem `V`.

## Bufory i pomiar I/O

- `fetchPage()` pobiera stronę indeksu przez bufor, a `storePage()` umieszcza zmienioną stronę w ramce i ustawia `dirty`. W danych operacje modyfikujące pobierają stronę przez `getPage(..., true)`.
- Przy braku wolnej ramki LRU wybiera stronę z najmniejszym `lastUsed`. Jeśli jest `dirty`, program zapisuje ją przed wyparciem. Dlatego zwykły odczyt może naliczyć zapis zmiany wykonanej podczas wcześniejszej komendy.
- `Q` zapisuje strony, które nadal są `dirty`. Liczniki dotyczą transferów stron indeksu i danych. Nagłówki oraz diagnostyczny podgląd `V` są obsługiwane poza tymi licznikami.

## Eksperyment

Skrypt [eksperyment.py](eksperyment.py) porównuje `d = 2, 4, 8` dla `N = 256, 1024, 4096` przy ośmiu ramkach indeksu. Dla `N = 4096` powtarza pomiar z 32 ramkami. Bufor danych ma cztery ramki we wszystkich próbach. Po przygotowaniu `N` rekordów skrypt wykonuje po 128 poleceń `R`, `U`, `I` i `D`. Każda konfiguracja ma trzy próby z ziarnami `101`, `202`, `303`. Końcowe `P` sprawdza zbiór kluczy. Skrypt zapisuje pomiary do `pomiary.csv`.

```powershell
python .\eksperyment.py .\x64\Debug\b_tree_project.exe
```

## Gdzie znaleźć kod

- [`BTree.cpp`](b_tree_project/BTree.cpp) i [`BTree.h`](b_tree_project/BTree.h) — operacje na drzewie, bufor indeksu i wolne strony.
- [`DataFile.cpp`](b_tree_project/DataFile.cpp) i [`DataFile.h`](b_tree_project/DataFile.h) — rekordy, strony danych, bufor i wolne sloty.
- [`Common.h`](b_tree_project/Common.h) — `DataRecord`, `IndexEntry`, stałe i `IOStats`.
- [`main.cpp`](b_tree_project/main.cpp) — polecenia, parametry uruchomienia i raportowanie I/O.
