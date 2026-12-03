# Financial Reconciliation DSA Project

A C++ transaction-reconciliation demo compiled to WebAssembly. Upload a bank-feed CSV and a general-ledger CSV to match transactions, inspect discrepancies, search vendor memo prefixes, query amount ranges, and download an audit report.

## Understanding `c_src/main.cpp`

The C++ file is organized into seven main sections. Each data structure has a specific job in the reconciliation process.

### Section 1: Transaction record and helper functions

`TransactionRecord` is the common data packet used by the rest of the program. It stores a transaction ID, date, memo, status, and amount. Amounts are stored as integer cents rather than floating-point dollars, which avoids imprecise comparisons such as `10.10` versus `10.1`.

The helper functions in this section:

- Parse an amount into cents and format cents back into a two-decimal amount.
- Copy CSV text into the record's fixed-size fields without overflowing them.
- Write CSV fields and transactions, adding quotes and escaping quotes when needed.

Example from the source:

```cpp
struct TransactionRecord {
    char id[64];
    char date[32];
    long long amountCents;
    char memo[256];
    char status[32];
};

string formatAmount(long long cents) {
    long long whole = cents / 100;
    int fraction = static_cast<int>(cents % 100);
    bool negative = cents < 0;
    if (negative) {
        whole = -whole;
        fraction = -fraction;
    }

    string result = negative ? "-" : "";
    result += to_string(whole) + ".";
    if (fraction < 10) result += "0";
    result += to_string(fraction);
    return result;
}
```

The struct gives every transaction a shared format. `amountCents` stores money as whole cents, while `formatAmount` turns those cents into a readable amount such as `12.50`.

### Section 2: Custom doubly linked list - audit trail

Each bank transaction is appended to a list in the order it was read. Every node has links to both the previous and next node. At the end of processing, the list is traversed to write `reconciliation_report.csv`, preserving the original bank-feed order.

Example from the source:

```cpp
void append(const TransactionRecord& rec) {
    ListNode* newNode = new ListNode(rec);
    if (!head) {
        head = tail = newNode;
    } else {
        tail->next = newNode;
        newNode->prev = tail;
        tail = newNode;
    }
    count++;
}
```

For the first record, both `head` and `tail` point to the new node. Later records are linked after the current tail, so adding a record does not require searching through the list.

### Section 3: Custom hash table - ledger matching

The general-ledger transactions are stored in a hash table with 101 buckets. A transaction ID is hashed to choose a bucket; collisions are kept in a linked chain. For each bank transaction, the table searches that bucket for the same ID and amount in cents. Once a ledger record is matched, it is marked as used, so it cannot match another bank row.

Lookup is expected to be close to `O(1)` when records are distributed across buckets, but can degrade if many records collide in one bucket.

Example from the source:

```cpp
bool findAndMarkMatched(const char* id, long long amountCents) {
    unsigned int idx = hashFunction(id);
    HashNode* curr = buckets[idx];
    while (curr) {
        if (strcmp(curr->record.id, id) == 0 &&
            curr->record.amountCents == amountCents &&
            strcmp(curr->record.status, "MATCHED") != 0) {
            strcpy(curr->record.status, "MATCHED");
            return true;
        }
        curr = curr->next;
    }
    return false;
}
```

This checks records in the ID's bucket, comparing both ID and amount. When it finds an unused match, it marks that ledger record as `MATCHED`; otherwise, it reports that no match was found.

### Section 4: Custom max-heap - discrepancies

Transactions that do not match the ledger are inserted into a max-heap backed by a dynamically resized array. The largest amount stays at the top. `extractMax` removes and returns that transaction, allowing the interface to inspect the highest-value discrepancy first.

Example from the source:

```cpp
void insert(const TransactionRecord& rec) {
    if (heapSize >= capacity) resize();
    array[heapSize] = rec;
    heapifyUp(heapSize);
    heapSize++;
}

bool extractMax(TransactionRecord& outRec) {
    if (heapSize == 0) return false;
    outRec = array[0];
    heapSize--;
    if (heapSize > 0) {
        array[0] = array[heapSize];
        heapifyDown(0);
    }
    return true;
}
```

Insertion places a new item at the end and `heapifyUp` restores the max-heap order. Extraction returns the root (the largest amount), moves the last item to the root, and `heapifyDown` restores the order.

### Section 5: AVL-balanced binary search tree - vendor prefixes

Bank transaction memos are stored as keys in a binary search tree. Rotations keep the tree balanced as keys are inserted. A prefix search finds the first key that could begin with the requested text and checks whether it actually does. This supports searches such as `ACME` matching `ACME OFFICE SUPPLIES`.

The index is ASCII-oriented; non-ASCII text is not supported consistently.

Example from the source:

```cpp
VendorNode* curr = root;
VendorNode* candidate = nullptr;
while (curr) {
    if (curr->memo >= value) {
        candidate = curr;
        curr = curr->left;
    } else {
        curr = curr->right;
    }
}
return candidate &&
    candidate->memo.compare(0, value.size(), value) == 0;
```

This excerpt comes from `searchPrefix`. It walks the ordered tree to find the first memo that is lexicographically at least as large as the prefix, then checks whether that memo starts with the prefix. The tree's insertion code uses AVL rotations to keep its height balanced.

### Section 6: Custom AVL tree - amount ranges

Every bank transaction is also inserted into an AVL tree ordered by amount in cents. For an amount-range request, the tree visits only branches that could contain values between the lower and upper limits, then writes matching transactions to `amount_range_report.csv`. Both range limits are inclusive.

Example from the source:

```cpp
if (node->record.amountCents >= minCents) {
    count += writeRangeRecursive(node->left, minCents, maxCents, output);
}
if (node->record.amountCents >= minCents &&
    node->record.amountCents <= maxCents) {
    writeTransactionCsv(output, node->record);
    count++;
}
if (node->record.amountCents <= maxCents) {
    count += writeRangeRecursive(node->right, minCents, maxCents, output);
}
```

Because the tree is ordered by amount, the function skips branches that cannot contain values in the requested interval. It writes each in-range transaction and returns the number written.

### Section 7: Global state and engine orchestration

This section connects the structures and exposes the C++ engine to the JavaScript interface:

1. `parseCSVLine` reads a four-column CSV row and handles quoted fields, commas inside quotes, and escaped quotes. Invalid or oversized fields are rejected.
2. `processFilesFromMEMFS` opens the uploaded files, clears the previous run's data, loads ledger rows into the hash table, and then processes bank rows.
3. Each bank row is matched, indexed, counted, and appended to the audit list. Unmatched rows also go into the max-heap.
4. The audit list writes the final reconciliation report.
5. `EMSCRIPTEN_KEEPALIVE` functions let JavaScript read totals, search a vendor prefix, run an amount-range query, and pop the highest discrepancy.

`processFilesFromMEMFS` returns `-1` if the ledger file cannot be opened, `-2` if the bank file cannot be opened, `-3` for malformed or unreadable CSV input, and `-4` if the audit report cannot be written. A successful run returns `0`.

The bank-row processing loop shows how the structures work together:

```cpp
while (getline(bankFile, line)) {
    if (line.empty()) continue;
    TransactionRecord rec{};
    if (!parseCSVLine(line.c_str(), rec)) return -3;
    totalProcessed++;

    vendorMemoTree.insert(rec.memo);
    if (glHashTable.findAndMarkMatched(rec.id, rec.amountCents)) {
        strcpy(rec.status, "MATCHED");
        totalMatched++;
    } else {
        totalUnmatched++;
        discrepancyQueue.insert(rec);
    }

    rangeTree.insert(rec);
    auditList.append(rec);
}
```

Each valid bank row is checked against the ledger. The loop records its status and adds it to the prefix index, amount-range tree, and audit list; unmatched rows are also added to the discrepancy heap.

The engine functions marked with `EMSCRIPTEN_KEEPALIVE` are callable from the JavaScript side. For example:

```cpp
EMSCRIPTEN_KEEPALIVE
int getTotalMatched() { return totalMatched; }
```

This lets the browser ask the C++ engine for a result such as the number of matched transactions.

## Data structures

| Structure | Project use | Main operation costs |
| --- | --- | --- |
| Separate-chaining hash table | Match ledger records by transaction ID and amount in cents | Expected `O(1)` lookup; worst case `O(n)` |
| Dynamic-array max-heap | Keep unmatched transactions ordered by amount; insert and pop the largest | `O(log n)` insert/pop; `O(1)` peek |
| AVL tree | Store bank transactions by amount and write an inclusive amount-range report | `O(log n)` insert; `O(log n + k)` range traversal for `k` results |
| AVL-balanced binary search tree | Find whether any memo starts with a given prefix | `O(log n)` string comparisons |
| Doubly linked list | Preserve bank-feed order and generate the reconciliation audit CSV | `O(1)` append; `O(n)` report |

Amounts are parsed and compared as integer cents. Each ledger record can be matched once. Every reconciliation run clears the previous run's structures and counters before loading the new files.

## CSV format

Both files need a header followed by four columns:

```csv
Transaction_ID,Date,Amount,Description
TX-001,2026-01-01,12.50,"Coffee shop, downtown"
```

Quoted fields, embedded commas, and escaped quotes (`""`) are supported. Malformed rows, oversized fixed-width fields, and invalid amounts cause the engine to return an error instead of silently processing partial data.

## Build and run

Install/activate the Emscripten SDK, then from the repository root build the browser engine:

```powershell
em++ c_src\main.cpp -O3 -o public\engine.js "-sEXPORTED_FUNCTIONS=['_free']" "-sEXPORTED_RUNTIME_METHODS=['FS','allocateUTF8','UTF8ToString']" -sALLOW_MEMORY_GROWTH=1
```

Serve the repository root with a local static web server and open `public\index.html`. The browser needs the generated `public\engine.js` and `public\engine.wasm`.

## Tests

After rebuilding the engine, run:

```powershell
node tests\engine.test.js
```

The integration test covers inclusive AVL ranges, heap extraction order, CSV quoting and cent rounding, one-to-one matching, malformed input, and resetting state between reconciliation runs.
