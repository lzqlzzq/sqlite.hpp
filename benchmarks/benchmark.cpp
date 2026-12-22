#include <sqlite.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace {
using Id = sqlite3_int64;
using View = std::string_view;
using Inputs = std::vector<std::tuple<Id, View, sqlite::BlobView>>;
using Results = std::vector<std::tuple<Id, std::string, std::string>>;

constexpr auto schema = "CREATE TABLE data(id INTEGER PRIMARY KEY, label TEXT, payload BLOB)";
constexpr auto insert_sql = "INSERT INTO data VALUES(?, ?, ?)";
constexpr auto scan_sql = "SELECT id, label, payload FROM data ORDER BY id";
constexpr auto lookup_sql = "SELECT id, label, payload FROM data WHERE id = ?";

// Touch both borrowed buffers without hashing the entire payload in the timed loop.
struct Digest {
    std::size_t count = 0;
    std::uint64_t value = 0;

    void operator()(Id id, View label, View payload) {
        if (label.size() != 32 || payload.size() != 128) throw std::runtime_error("Wrong field size");
        ++count;
        value = value * 31 + static_cast<std::uint64_t>(id) * 257 +
                static_cast<unsigned char>(label.front()) * 256u +
                static_cast<unsigned char>(payload.back());
    }

    void operator()(Id id, View label, sqlite::BlobView payload) {
        (*this)(id, label, View(static_cast<const char*>(payload.data), payload.size));
    }
};

struct Wrapper {
    sqlite::Connection db;

    explicit Wrapper(int flags) : db(":memory:", flags) { db.execute(schema); }

    void insert(const Inputs& rows) { db.executemany(insert_sql, rows); }

    void lookup(const Inputs& rows, Digest& digest, View workload) {
        if (workload == "lookup") {
            for (const auto& row : rows)
                db.for_each<Id, View, View>(lookup_sql, digest, std::get<0>(row));
            return;
        }
        auto query = db.prepare(lookup_sql);
        if (workload == "prepared") {
            for (const auto& row : rows)
                query.for_each<Id, View, View>(digest, std::get<0>(row));
        } else {
            for (const auto& row : rows)
                query.for_each<Id, View, sqlite::BlobView>(sqlite::unchecked, digest, std::get<0>(row));
        }
    }

    void stream(Digest& digest, bool unchecked = false) {
        if (unchecked)
            db.for_each<Id, View, sqlite::BlobView>(sqlite::unchecked, scan_sql, digest);
        else
            db.for_each<Id, View, View>(scan_sql, digest);
    }

    Results collect() { return db.execute<Id, std::string, std::string>(scan_sql); }
};

class Native {
    using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
    std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> db{nullptr, sqlite3_close_v2};

    void check(int rc) const {
        if (rc != SQLITE_OK)
            throw std::runtime_error(db ? sqlite3_errmsg(db.get()) : sqlite3_errstr(rc));
    }

    void exec(const char* sql) { check(sqlite3_exec(db.get(), sql, nullptr, nullptr, nullptr)); }

    Statement prepare(const char* sql) {
        sqlite3_stmt* raw = nullptr;
        const int rc = sqlite3_prepare_v2(db.get(), sql, -1, &raw, nullptr);
        Statement stmt(raw, sqlite3_finalize);
        check(rc);
        return stmt;
    }

    template <class Visit>
    void read(sqlite3_stmt* stmt, Visit&& visit) {
        int rc;
        while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
            const auto id = sqlite3_column_int64(stmt, 0);
            const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
            const auto* bytes = static_cast<const char*>(sqlite3_column_blob(stmt, 2));
            if (!text || !bytes) throw std::runtime_error("Expected nonempty TEXT and BLOB");
            visit(id, View(text, static_cast<std::size_t>(sqlite3_column_bytes(stmt, 1))),
                  View(bytes, static_cast<std::size_t>(sqlite3_column_bytes(stmt, 2))));
        }
        if (rc != SQLITE_DONE) check(rc);
    }

public:
    explicit Native(int flags) {
        sqlite3* raw = nullptr;
        const int rc = sqlite3_open_v2(":memory:", &raw, flags, nullptr);
        db.reset(raw);
        check(rc);
        exec(schema);
    }

    void insert(const Inputs& rows) {
        exec("BEGIN IMMEDIATE");
        auto stmt = prepare(insert_sql);
        for (const auto& [id, label, payload] : rows) {
            check(sqlite3_bind_int64(stmt.get(), 1, id));
            check(sqlite3_bind_text64(stmt.get(), 2, label.data(), label.size(), SQLITE_STATIC,
                                      SQLITE_UTF8));
            check(sqlite3_bind_blob64(stmt.get(), 3, payload.data, payload.size, SQLITE_STATIC));
            const int rc = sqlite3_step(stmt.get());
            if (rc != SQLITE_DONE) check(rc);
            // Every slot is rebound on the next iteration. The input buffers outlive this statement.
            check(sqlite3_reset(stmt.get()));
        }
        exec("COMMIT");
    }

    void lookup(const Inputs& rows, Digest& digest, View) {
        auto stmt = prepare(lookup_sql);
        for (const auto& row : rows) {
            check(sqlite3_bind_int64(stmt.get(), 1, std::get<0>(row)));
            read(stmt.get(), digest);
            check(sqlite3_reset(stmt.get()));
        }
    }

    void stream(Digest& digest, bool = false) { read(prepare(scan_sql).get(), digest); }

    Results collect() {
        Results out;
        read(prepare(scan_sql).get(), [&](Id id, View label, View payload) {
            out.emplace_back(id, std::string(label), std::string(payload));
        });
        return out;
    }
};

// VmHWM covers the whole process, including the database, inputs and C++ allocations.
long peak_rss_kib() {
#ifdef __linux__
    std::ifstream status("/proc/self/status");
    std::string key;
    while (status >> key) {
        long kib;
        if (key == "VmHWM:" && status >> kib) return kib;
        std::getline(status, key);
    }
#endif
    return -1;
}

template <class Database>
void run(View api, View workload, std::size_t size, View mode) {
    // Borrow slices of two stable buffers. Every 128-byte payload contains binary data.
    std::string letters(256, 'a');
    std::string binary(256, '\0');
    for (std::size_t i = 0; i < letters.size(); ++i) {
        letters[i] = static_cast<char>('a' + i % 26);
        binary[i] = static_cast<char>(i % 128);
    }
    Inputs rows;
    rows.reserve(size);
    for (std::size_t i = 0; i < size; ++i) {
        rows.emplace_back(static_cast<Id>(i + 1), View(letters).substr(i % 128, 32),
                          sqlite::as_blob(View(binary).substr(i % 128, 128)));
    }

    const bool lookup =
        workload == "lookup" || workload == "prepared" || workload == "prepared_unchecked";
    const int mutex = mode == "nomutex" ? SQLITE_OPEN_NOMUTEX : SQLITE_OPEN_FULLMUTEX;
    Database db(SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | mutex);
    if (workload != "insert") db.insert(rows);
    if (lookup) std::shuffle(rows.begin(), rows.end(), std::mt19937(42));

    Results owned;
    Digest actual;
    const auto baseline = sqlite3_memory_used();
    sqlite3_memory_highwater(1);
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    if (workload == "insert")
        db.insert(rows);
    else if (lookup)
        db.lookup(rows, actual, workload);
    else if (workload == "stream" || workload == "stream_unchecked")
        db.stream(actual, workload == "stream_unchecked");
    else if (workload == "collect")
        owned = db.collect();
    else
        throw std::invalid_argument("Unknown workload");
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
    const auto peak = sqlite3_memory_highwater(0);
    const auto rss = peak_rss_kib();

    // Validate after sampling. Inserts need a separate readback. Collected rows stay live above.
    if (workload == "insert") db.stream(actual);
    for (const auto& row : owned)
        std::apply(actual, row);
    Digest expected;
    for (const auto& [id, label, payload] : rows) {
        expected(id, label, View(static_cast<const char*>(payload.data), payload.size));
    }
    if (actual.count != size || actual.value != expected.value) {
        throw std::runtime_error("Row count or digest mismatch");
    }

    std::cout << "api,workload,rows,elapsed_ns,peak_rss_kib,sqlite_base_bytes,sqlite_peak_bytes,digest,"
                 "sqlite_version,mutex\n"
              << api << ',' << workload << ',' << size << ',' << elapsed.count() << ',' << rss << ','
              << baseline << ',' << peak << ',' << actual.value << ',' << sqlite3_libversion() << ','
              << mode << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 4 && argc != 5) {
            throw std::invalid_argument(
                "Usage: sqlite_hpp_benchmark native|hpp insert|lookup|prepared|prepared_unchecked|"
                "stream|stream_unchecked|collect ROWS [fullmutex|nomutex]");
        }
        const View mode = argc == 5 ? argv[4] : "fullmutex";
        if (mode != "fullmutex" && mode != "nomutex")
            throw std::invalid_argument("Expected fullmutex or nomutex");
        const View api(argv[1]);
        const View count(argv[3]);
        unsigned size = 0;
        const auto end = count.data() + count.size();
        const auto parsed = std::from_chars(count.data(), end, size);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !size)
            throw std::invalid_argument("ROWS must be a positive integer");
        if (api == "native")
            run<Native>(api, argv[2], size, mode);
        else if (api == "hpp")
            run<Wrapper>(api, argv[2], size, mode);
        else
            throw std::invalid_argument("Expected native or hpp");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
