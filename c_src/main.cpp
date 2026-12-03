#include <iostream>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstring>
#include <string>
#include <vector>
#include <emscripten.h>
using namespace std;
// ==========================================
// 1. Transaction Record Struct
// ==========================================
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

bool parseAmountCents(const string& text, long long& cents) {
    size_t pos = 0;
    while (pos < text.size() && isspace(static_cast<unsigned char>(text[pos]))) pos++;

    bool negative = false;
    if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
        negative = text[pos] == '-';
        pos++;
    }

    const unsigned long long limit = negative
        ? static_cast<unsigned long long>(LLONG_MAX) + 1ULL
        : static_cast<unsigned long long>(LLONG_MAX);
    const unsigned long long maxWhole = limit / 100ULL;
    unsigned long long whole = 0;
    bool hasDigit = false;

    while (pos < text.size() && isdigit(static_cast<unsigned char>(text[pos]))) {
        hasDigit = true;
        unsigned int digit = static_cast<unsigned int>(text[pos] - '0');
        if (whole > maxWhole / 10ULL ||
            (whole == maxWhole / 10ULL && digit > maxWhole % 10ULL)) {
            return false;
        }
        whole = whole * 10ULL + digit;
        pos++;
    }

    unsigned int fraction = 0;
    int fractionalDigits = 0;
    int roundingDigit = 0;
    if (pos < text.size() && text[pos] == '.') {
        pos++;
        while (pos < text.size() && isdigit(static_cast<unsigned char>(text[pos]))) {
            hasDigit = true;
            if (fractionalDigits < 2) {
                fraction = fraction * 10 + static_cast<unsigned int>(text[pos] - '0');
            } else if (fractionalDigits == 2) {
                roundingDigit = text[pos] - '0';
            }
            fractionalDigits++;
            pos++;
        }
        if (fractionalDigits == 1) fraction *= 10;
    }

    while (pos < text.size() && isspace(static_cast<unsigned char>(text[pos]))) pos++;
    if (!hasDigit || pos != text.size()) return false;

    unsigned long long magnitude = whole * 100ULL + fraction;
    if (roundingDigit >= 5) magnitude++;
    if (magnitude > limit) return false;

    if (negative) {
        cents = magnitude == limit
            ? LLONG_MIN
            : -static_cast<long long>(magnitude);
    } else {
        cents = static_cast<long long>(magnitude);
    }
    return true;
}

bool copyField(char* destination, size_t capacity, const string& value) {
    if (value.size() >= capacity) return false;
    memcpy(destination, value.c_str(), value.size() + 1);
    return true;
}

void writeCsvField(ostream& output, const char* value) {
    bool needsQuotes = false;
    for (const char* curr = value; *curr; curr++) {
        if (*curr == ',' || *curr == '"' || *curr == '\r' || *curr == '\n') {
            needsQuotes = true;
            break;
        }
    }

    if (!needsQuotes) {
        output << value;
        return;
    }

    output << '"';
    for (const char* curr = value; *curr; curr++) {
        if (*curr == '"') output << '"';
        output << *curr;
    }
    output << '"';
}

void writeTransactionCsv(ostream& output, const TransactionRecord& record) {
    writeCsvField(output, record.id);
    output << ',';
    writeCsvField(output, record.date);
    output << ',' << formatAmount(record.amountCents) << ',';
    writeCsvField(output, record.memo);
    output << ',';
    writeCsvField(output, record.status);
    output << '\n';
}

// ==========================================
// 2. Custom Doubly Linked List (Audit Trail)
// ==========================================
struct ListNode {
    TransactionRecord record;
    ListNode* prev;
    ListNode* next;
    ListNode(const TransactionRecord& rec) : record(rec), prev(nullptr), next(nullptr) {}
};

class CustomDoublyLinkedList {
private:
    ListNode* head;
    ListNode* tail;
    int count;

public:
    CustomDoublyLinkedList() : head(nullptr), tail(nullptr), count(0) {}

    void clear() {
        ListNode* curr = head;
        while (curr) {
            ListNode* temp = curr;
            curr = curr->next;
            delete temp;
        }
        head = tail = nullptr;
        count = 0;
    }

    ~CustomDoublyLinkedList() { clear(); }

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

    int size() const { return count; }

    void writeCsv(ostream& output) const {
        output << "Transaction_ID,Date,Amount,Description,Status\n";
        for (ListNode* curr = head; curr; curr = curr->next) {
            writeTransactionCsv(output, curr->record);
        }
    }
};

// ==========================================
// 3. Custom HashTable (O(1) Exact Matching)
// ==========================================
struct HashNode {
    TransactionRecord record;
    HashNode* next;
    HashNode(const TransactionRecord& rec) : record(rec), next(nullptr) {}
};

class CustomHashTable {
private:
    static const int BUCKET_COUNT = 101;
    HashNode* buckets[BUCKET_COUNT];

    unsigned int hashFunction(const char* str) {
        unsigned int hash = 5381;
        int c;
        while ((c = *str++)) {
            hash = ((hash << 5) + hash) + c;
        }
        return hash % BUCKET_COUNT;
    }

public:
    CustomHashTable() {
        for (int i = 0; i < BUCKET_COUNT; i++) buckets[i] = nullptr;
    }

    void clear() {
        for (int i = 0; i < BUCKET_COUNT; i++) {
            HashNode* curr = buckets[i];
            while (curr) {
                HashNode* temp = curr;
                curr = curr->next;
                delete temp;
            }
            buckets[i] = nullptr;
        }
    }

    ~CustomHashTable() { clear(); }

    void insert(const TransactionRecord& rec) {
        unsigned int idx = hashFunction(rec.id);
        HashNode* newNode = new HashNode(rec);
        newNode->next = buckets[idx];
        buckets[idx] = newNode;
    }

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
};

// ==========================================
// 4. Custom MaxHeap (Priority Discrepancy Queue)
// ==========================================
class CustomMaxHeap {
private:
    TransactionRecord* array;
    int capacity;
    int heapSize;

    void resize() {
        capacity *= 2;
        TransactionRecord* newArr = new TransactionRecord[capacity];
        for (int i = 0; i < heapSize; i++) {
            newArr[i] = array[i];
        }
        delete[] array;
        array = newArr;
    }

    void heapifyUp(int index) {
        while (index > 0) {
            int parent = (index - 1) / 2;
            if (array[index].amountCents > array[parent].amountCents) {
                TransactionRecord temp = array[index];
                array[index] = array[parent];
                array[parent] = temp;
                index = parent;
            } else {
                break;
            }
        }
    }

    void heapifyDown(int index) {
        while (true) {
            int largest = index;
            int left = index * 2 + 1;
            int right = index * 2 + 2;

            if (left < heapSize &&
                array[left].amountCents > array[largest].amountCents) {
                largest = left;
            }
            if (right < heapSize &&
                array[right].amountCents > array[largest].amountCents) {
                largest = right;
            }
            if (largest == index) return;

            TransactionRecord temp = array[index];
            array[index] = array[largest];
            array[largest] = temp;
            index = largest;
        }
    }

public:
    CustomMaxHeap() : capacity(16), heapSize(0) {
        array = new TransactionRecord[capacity];
    }

    ~CustomMaxHeap() {
        delete[] array;
    }

    void insert(const TransactionRecord& rec) {
        if (heapSize >= capacity) resize();
        array[heapSize] = rec;
        heapifyUp(heapSize);
        heapSize++;
    }

    int size() const { return heapSize; }

    void clear() { heapSize = 0; }

    bool getMax(TransactionRecord& outRec) {
        if (heapSize == 0) return false;
        outRec = array[0];
        return true;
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
};

// ==========================================
// 5. Custom Binary Search Tree (Vendor Prefix Search)
// ==========================================
struct VendorNode {
    string memo;
    VendorNode* left;
    VendorNode* right;
    int height;

    VendorNode(const string& value)
        : memo(value), left(nullptr), right(nullptr), height(1) {}
};

class CustomBinarySearchTree {
private:
    VendorNode* root;

    int getHeight(VendorNode* node) {
        return node ? node->height : 0;
    }

    int getBalance(VendorNode* node) {
        return node ? getHeight(node->left) - getHeight(node->right) : 0;
    }

    VendorNode* rightRotate(VendorNode* y) {
        VendorNode* x = y->left;
        VendorNode* subtree = x->right;
        x->right = y;
        y->left = subtree;
        y->height = 1 + max(getHeight(y->left), getHeight(y->right));
        x->height = 1 + max(getHeight(x->left), getHeight(x->right));
        return x;
    }

    VendorNode* leftRotate(VendorNode* x) {
        VendorNode* y = x->right;
        VendorNode* subtree = y->left;
        y->left = x;
        x->right = subtree;
        x->height = 1 + max(getHeight(x->left), getHeight(x->right));
        y->height = 1 + max(getHeight(y->left), getHeight(y->right));
        return y;
    }

    VendorNode* balanceNode(VendorNode* node) {
        node->height = 1 + max(getHeight(node->left), getHeight(node->right));
        int balance = getBalance(node);

        if (balance > 1) {
            if (getBalance(node->left) < 0) {
                node->left = leftRotate(node->left);
            }
            return rightRotate(node);
        }
        if (balance < -1) {
            if (getBalance(node->right) > 0) {
                node->right = rightRotate(node->right);
            }
            return leftRotate(node);
        }
        return node;
    }

    VendorNode* insertRecursive(VendorNode* node, const string& memo) {
        if (!node) return new VendorNode(memo);

        if (memo < node->memo) {
            node->left = insertRecursive(node->left, memo);
        } else if (memo > node->memo) {
            node->right = insertRecursive(node->right, memo);
        } else {
            return node;
        }

        return balanceNode(node);
    }

    void destroyRecursive(VendorNode* node) {
        if (!node) return;
        destroyRecursive(node->left);
        destroyRecursive(node->right);
        delete node;
    }

public:
    CustomBinarySearchTree() : root(nullptr) {}
    ~CustomBinarySearchTree() { clear(); }

    void clear() {
        destroyRecursive(root);
        root = nullptr;
    }

    void insert(const char* str) {
        string memo;
        for (int i = 0; str[i] != '\0'; i++) {
            unsigned char idx = (unsigned char)str[i];
            if (idx >= 128) continue;
            memo += (char)idx;
        }
        root = insertRecursive(root, memo);
    }

    bool searchPrefix(const char* prefix) {
        string value;
        for (int i = 0; prefix[i] != '\0'; i++) {
            unsigned char idx = (unsigned char)prefix[i];
            if (idx >= 128) return false;
            value += (char)idx;
        }
        if (value.empty()) return true;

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
    }
};

// ==========================================
// 6. Custom AVL Tree (Dollar Range Queries)
// ==========================================
struct AVLNode {
    TransactionRecord record;
    AVLNode* left;
    AVLNode* right;
    int height;
    AVLNode(const TransactionRecord& rec) 
        : record(rec), left(nullptr), right(nullptr), height(1) {}
};

class CustomAVLTree {
private:
    AVLNode* root;

    int getHeight(AVLNode* n) { return n ? n->height : 0; }
    int getBalance(AVLNode* n) { return n ? getHeight(n->left) - getHeight(n->right) : 0; }
    int maxVal(int a, int b) { return (a > b) ? a : b; }

    AVLNode* rightRotate(AVLNode* y) {
        AVLNode* x = y->left;
        AVLNode* T2 = x->right;
        x->right = y;
        y->left = T2;
        y->height = maxVal(getHeight(y->left), getHeight(y->right)) + 1;
        x->height = maxVal(getHeight(x->left), getHeight(x->right)) + 1;
        return x;
    }

    AVLNode* leftRotate(AVLNode* x) {
        AVLNode* y = x->right;
        AVLNode* T2 = y->left;
        y->left = x;
        x->right = T2;
        x->height = maxVal(getHeight(x->left), getHeight(x->right)) + 1;
        y->height = maxVal(getHeight(y->left), getHeight(y->right)) + 1;
        return y;
    }

    AVLNode* insertRecursive(AVLNode* node, const TransactionRecord& rec) {
        if (!node) return new AVLNode(rec);

        if (rec.amountCents < node->record.amountCents)
            node->left = insertRecursive(node->left, rec);
        else
            node->right = insertRecursive(node->right, rec);

        node->height = 1 + maxVal(getHeight(node->left), getHeight(node->right));
        int balance = getBalance(node);

        if (balance > 1) {
            if (getBalance(node->left) < 0) {
                node->left = leftRotate(node->left);
            }
            return rightRotate(node);
        }
        if (balance < -1) {
            if (getBalance(node->right) > 0) {
                node->right = rightRotate(node->right);
            }
            return leftRotate(node);
        }
        return node;
    }

    void destroyRecursive(AVLNode* node) {
        if (!node) return;
        destroyRecursive(node->left);
        destroyRecursive(node->right);
        delete node;
    }

    int writeRangeRecursive(
        AVLNode* node,
        long long minCents,
        long long maxCents,
        ostream& output
    ) const {
        if (!node) return 0;

        int count = 0;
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
        return count;
    }

public:
    CustomAVLTree() : root(nullptr) {}
    ~CustomAVLTree() { clear(); }

    void clear() {
        destroyRecursive(root);
        root = nullptr;
    }

    void insert(const TransactionRecord& rec) {
        root = insertRecursive(root, rec);
    }

    int writeRangeCsv(long long minCents, long long maxCents, ostream& output) const {
        output << "Transaction_ID,Date,Amount,Description,Status\n";
        return writeRangeRecursive(root, minCents, maxCents, output);
    }
};

// ==========================================
// 7. Global State & Engine Orchestration
// ==========================================
CustomHashTable glHashTable;
CustomDoublyLinkedList auditList;
CustomMaxHeap discrepancyQueue;
CustomBinarySearchTree vendorMemoTree;
CustomAVLTree rangeTree;

int totalProcessed = 0;
int totalMatched = 0;
int totalUnmatched = 0;

extern "C" {

bool parseCSVLine(const char* line, TransactionRecord& rec) {
    vector<string> columns;
    string field;
    bool insideQuotes = false;
    bool afterClosingQuote = false;

    for (size_t i = 0; line[i] != '\0'; i++) {
        char ch = line[i];
        if (insideQuotes) {
            if (ch == '"') {
                if (line[i + 1] == '"') {
                    field += '"';
                    i++;
                } else {
                    insideQuotes = false;
                    afterClosingQuote = true;
                }
            } else if (ch == '\r' || ch == '\n') {
                return false;
            } else {
                field += ch;
            }
        } else if (ch == ',') {
            columns.push_back(field);
            field.clear();
            afterClosingQuote = false;
        } else if (ch == '"' && field.empty() && !afterClosingQuote) {
            insideQuotes = true;
        } else if (ch == '\r' || ch == '\n') {
            break;
        } else if (afterClosingQuote) {
            if (!isspace(static_cast<unsigned char>(ch))) return false;
        } else {
            if (ch == '"') return false;
            field += ch;
        }
    }

    if (insideQuotes) return false;
    columns.push_back(field);
    if (columns.size() != 4) return false;

    rec = TransactionRecord{};
    if (!copyField(rec.id, sizeof(rec.id), columns[0]) ||
        !copyField(rec.date, sizeof(rec.date), columns[1]) ||
        !copyField(rec.memo, sizeof(rec.memo), columns[3]) ||
        !parseAmountCents(columns[2], rec.amountCents)) {
        return false;
    }
    strcpy(rec.status, "UNMATCHED");
    return true;
}

EMSCRIPTEN_KEEPALIVE
int processFilesFromMEMFS(const char* bankFilePath, const char* glFilePath) {
    ifstream glFile(glFilePath);
    if (!glFile.is_open()) return -1;
    ifstream bankFile(bankFilePath);
    if (!bankFile.is_open()) return -2;

    glHashTable.clear();
    auditList.clear();
    discrepancyQueue.clear();
    vendorMemoTree.clear();
    rangeTree.clear();
    totalProcessed = 0;
    totalMatched = 0;
    totalUnmatched = 0;

    string line;
    if (!getline(glFile, line) || !getline(bankFile, line)) return -3;

    while (getline(glFile, line)) {
        if (line.empty()) continue;
        TransactionRecord rec{};
        if (!parseCSVLine(line.c_str(), rec)) return -3;
        glHashTable.insert(rec);
    }
    if (glFile.bad()) return -3;

    while (getline(bankFile, line)) {
        if (line.empty()) continue;
        TransactionRecord rec{};
        if (!parseCSVLine(line.c_str(), rec)) return -3;
        totalProcessed++;

        // Add memo to the vendor prefix search tree
        vendorMemoTree.insert(rec.memo);

        if (glHashTable.findAndMarkMatched(rec.id, rec.amountCents)) {
            strcpy(rec.status, "MATCHED");
            totalMatched++;
        } else {
            totalUnmatched++;
            // Push discrepancy into MaxHeap
            discrepancyQueue.insert(rec);
        }

        rangeTree.insert(rec);
        auditList.append(rec);
    }
    if (bankFile.bad()) return -3;

    ofstream reportFile("/reconciliation_report.csv");
    if (!reportFile.is_open()) return -4;
    auditList.writeCsv(reportFile);
    reportFile.close();
    if (!reportFile) return -4;
    return 0;
}

EMSCRIPTEN_KEEPALIVE
int getTotalProcessed() { return totalProcessed; }

EMSCRIPTEN_KEEPALIVE
int getTotalMatched() { return totalMatched; }

EMSCRIPTEN_KEEPALIVE
int getTotalUnmatched() { return totalUnmatched; }

EMSCRIPTEN_KEEPALIVE
int getDiscrepancyQueueSize() { return discrepancyQueue.size(); }

EMSCRIPTEN_KEEPALIVE
int queryAmountRange(const char* minAmount, const char* maxAmount) {
    long long minCents;
    long long maxCents;
    if (!minAmount || !maxAmount ||
        !parseAmountCents(minAmount, minCents) ||
        !parseAmountCents(maxAmount, maxCents)) {
        return -1;
    }
    if (minCents > maxCents) return -2;

    ofstream rangeReport("/amount_range_report.csv");
    if (!rangeReport.is_open()) return -3;
    int resultCount = rangeTree.writeRangeCsv(minCents, maxCents, rangeReport);
    rangeReport.close();
    if (!rangeReport) return -3;
    return resultCount;
}

EMSCRIPTEN_KEEPALIVE
const char* popHighestDiscrepancy() {
    static string summary;
    TransactionRecord rec;
    if (!discrepancyQueue.extractMax(rec)) {
        summary = "No discrepancies remain.";
        return summary.c_str();
    }
    summary = string(rec.id) + " | " + formatAmount(rec.amountCents) +
        " | " + rec.memo;
    return summary.c_str();
}

EMSCRIPTEN_KEEPALIVE
bool searchVendorPrefix(const char* prefix) {
    return vendorMemoTree.searchPrefix(prefix);
}

}