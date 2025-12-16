#include <bits/stdc++.h>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <fstream>
#include <unordered_map>
#include <chrono>
#include <filesystem>

using namespace std;
using namespace std::chrono;
namespace fs = std::filesystem;

// --------------------- PATH HANDLING ---------------------
string normalizePath(string path) {
    if (!path.empty() &&
        ((path.front() == '"' && path.back() == '"') ||
         (path.front() == '\'' && path.back() == '\''))) {
        path = path.substr(1, path.size() - 2);
    }

    replace(path.begin(), path.end(), '\\', '/');

    while (path.size() > 1 && path.back() == '/')
        path.pop_back();

    try {
        fs::path p = fs::absolute(path);
        p = fs::weakly_canonical(p);
        path = p.generic_string();
    } catch (...) {
        path = fs::absolute(fs::path(path)).generic_string();
    }
    return path;
}

// --------------------- THREAD-SAFE QUEUE ---------------------
template<typename T>
class SafeQueue {
    queue<T> q;
    mutex m;
    condition_variable cv;
public:
    void push(T v) {
        unique_lock<mutex> lock(m);
        q.push(v);
        cv.notify_one();
    }

    T pop() {
        unique_lock<mutex> lock(m);
        cv.wait(lock, [&]{ return !q.empty(); });
        T v = q.front();
        q.pop();
        return v;
    }

    bool empty() {
        unique_lock<mutex> lock(m);
        return q.empty();
    }
};

// --------------------- HUFFMAN TREE ---------------------
struct HuffmanNode {
    char ch;
    int freq;
    HuffmanNode *left, *right;
    HuffmanNode(char c, int f) : ch(c), freq(f), left(nullptr), right(nullptr) {}
};

struct Compare {
    bool operator()(HuffmanNode* a, HuffmanNode* b) {
        return a->freq > b->freq;
    }
};

HuffmanNode* buildHuffmanTree(const unordered_map<char,int>& freq) {
    priority_queue<HuffmanNode*, vector<HuffmanNode*>, Compare> pq;
    for (auto& [c,f] : freq)
        pq.push(new HuffmanNode(c,f));

    while (pq.size() > 1) {
        auto l = pq.top(); pq.pop();
        auto r = pq.top(); pq.pop();
        auto p = new HuffmanNode('\0', l->freq + r->freq);
        p->left = l;
        p->right = r;
        pq.push(p);
    }
    return pq.top();
}

void generateCodes(HuffmanNode* root, string code, unordered_map<char,string>& codes) {
    if (!root) return;
    if (!root->left && !root->right)
        codes[root->ch] = code;
    generateCodes(root->left, code + "0", codes);
    generateCodes(root->right, code + "1", codes);
}

// --------------------- COMPRESSION ---------------------
vector<char> compressChunk(
    const vector<char>& chunk,
    unordered_map<char,string>& outCodes,
    uint32_t& validBits
) {
    unordered_map<char,int> freq;
    for (char c : chunk) freq[c]++;

    auto* root = buildHuffmanTree(freq);
    unordered_map<char,string> codes;
    generateCodes(root, "", codes);
    outCodes = codes;

    string bits;
    for (char c : chunk) bits += codes[c];

    validBits = bits.size();  // ✅ FIX

    vector<char> compressed;
    for (size_t i = 0; i < bits.size(); i += 8) {
        string byte = bits.substr(i, 8);
        while (byte.size() < 8) byte += '0';
        compressed.push_back(static_cast<char>(stoi(byte, nullptr, 2)));
    }
    return compressed;
}

// --------------------- WORKER THREAD ---------------------
void worker(
    SafeQueue<pair<int, vector<char>>>& inQ,
    SafeQueue<pair<int, tuple<vector<char>, unordered_map<char,string>, uint32_t>>>& outQ
) {
    while (true) {
        auto [id, chunk] = inQ.pop();
        if (chunk.empty()) break;

        unordered_map<char,string> codes;
        uint32_t validBits;
        auto compressed = compressChunk(chunk, codes, validBits);
        outQ.push({id, {compressed, codes, validBits}});
    }
}

// --------------------- FILE IO ---------------------
vector<char> readChunk(ifstream& f, size_t size) {
    vector<char> buf(size);
    f.read(buf.data(), size);
    buf.resize(f.gcount());
    return buf;
}

void writeMetadata(ofstream& out, unordered_map<char,string>& codes) {
    uint32_t sz = codes.size();
    out.write((char*)&sz, sizeof(sz));
    for (auto& [c, code] : codes) {
        out.write(&c, 1);
        uint32_t len = code.size();
        out.write((char*)&len, sizeof(len));
        out.write(code.data(), len);
    }
}

unordered_map<string,char> readMetadata(ifstream& in) {
    unordered_map<string,char> codes;
    uint32_t sz;
    in.read((char*)&sz, sizeof(sz));
    for (uint32_t i = 0; i < sz; i++) {
        char c;
        uint32_t len;
        in.read(&c, 1);
        in.read((char*)&len, sizeof(len));
        string code(len, '\0');
        in.read(&code[0], len);
        codes[code] = c;
    }
    return codes;
}

// --------------------- DECOMPRESSION ---------------------
string bytesToBits(const vector<char>& bytes) {
    string bits;
    for (unsigned char b : bytes)
        for (int i = 7; i >= 0; i--)
            bits += ((b >> i) & 1) ? '1' : '0';
    return bits;
}

vector<char> decompressChunk(
    const vector<char>& data,
    const unordered_map<string,char>& codes,
    uint32_t validBits
) {
    string bits = bytesToBits(data);
    bits.resize(validBits);  // ✅ FIX

    vector<char> out;
    string cur;
    for (char b : bits) {
        cur += b;
        if (codes.count(cur)) {
            out.push_back(codes.at(cur));
            cur.clear();
        }
    }
    return out;
}

// --------------------- MAIN ---------------------
int main() {
    string inPath, outPath, mode;
    int THREADS = 4;
    size_t CHUNK = 1024 * 1024;

    cout << "Mode (c/d): "; getline(cin, mode);
    cout << "Input file: "; getline(cin, inPath);
    cout << "Output file: "; getline(cin, outPath);

    inPath = normalizePath(inPath);
    outPath = normalizePath(outPath);

    ifstream in(inPath, ios::binary);
    ofstream out(outPath, ios::binary);

    auto start = high_resolution_clock::now();

    if (mode == "c") {
        SafeQueue<pair<int, vector<char>>> inQ;
        SafeQueue<pair<int, tuple<vector<char>, unordered_map<char,string>, uint32_t>>> outQ;

        vector<thread> ts;
        for (int i = 0; i < THREADS; i++)
            ts.emplace_back(worker, ref(inQ), ref(outQ));

        int id = 0;
        while (!in.eof()) {
            auto chunk = readChunk(in, CHUNK);
            if (!chunk.empty())
                inQ.push({id++, chunk});
        }

        for (int i = 0; i < THREADS; i++)
            inQ.push({-1, {}});

        for (auto& t : ts) t.join();

        vector<tuple<vector<char>, unordered_map<char,string>, uint32_t>> all(id);
        while (!outQ.empty()) {
            auto [i, data] = outQ.pop();
            all[i] = data;
        }

        for (auto& [data, codes, bits] : all) {
            writeMetadata(out, codes);
            out.write((char*)&bits, sizeof(bits));
            uint32_t sz = data.size();
            out.write((char*)&sz, sizeof(sz));
            out.write(data.data(), sz);
        }
    } else {
        while (in.peek() != EOF) {
            auto codes = readMetadata(in);
            uint32_t validBits, sz;
            in.read((char*)&validBits, sizeof(validBits));
            in.read((char*)&sz, sizeof(sz));
            vector<char> buf(sz);
            in.read(buf.data(), sz);
            auto dec = decompressChunk(buf, codes, validBits);
            out.write(dec.data(), dec.size());
        }
    }

    auto end = high_resolution_clock::now();
    cout << "Done in "
         << duration_cast<milliseconds>(end - start).count()/1000.0
         << " seconds\n";
}
