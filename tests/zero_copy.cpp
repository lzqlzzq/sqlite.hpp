// Optional GNU ld probe. Observe both sides of the wrapper at the SQLite API boundary.
#include <sqlite.hpp>

#include <iostream>

namespace {
const char* input_text;
const void* input_blob;
const unsigned char* output_text;
const void* output_blob;
std::size_t text_binds;
std::size_t blob_binds;
bool borrowed = true;
} // namespace

extern "C" {
using Destructor = void (*)(void*);

int __real_sqlite3_bind_text64(sqlite3_stmt*, int, const char*, sqlite3_uint64, Destructor,
                               unsigned char);
int __real_sqlite3_bind_blob64(sqlite3_stmt*, int, const void*, sqlite3_uint64, Destructor);
const unsigned char* __real_sqlite3_column_text(sqlite3_stmt*, int);
const void* __real_sqlite3_column_blob(sqlite3_stmt*, int);

int __wrap_sqlite3_bind_text64(sqlite3_stmt* stmt, int i, const char* ptr, sqlite3_uint64 len,
                               Destructor destroy, unsigned char encoding) {
    ++text_binds;
    borrowed &= ptr == input_text && destroy == SQLITE_STATIC;
    return __real_sqlite3_bind_text64(stmt, i, ptr, len, destroy, encoding);
}

int __wrap_sqlite3_bind_blob64(sqlite3_stmt* stmt, int i, const void* ptr, sqlite3_uint64 len,
                               Destructor destroy) {
    ++blob_binds;
    borrowed &= ptr == input_blob && destroy == SQLITE_STATIC;
    return __real_sqlite3_bind_blob64(stmt, i, ptr, len, destroy);
}

const unsigned char* __wrap_sqlite3_column_text(sqlite3_stmt* stmt, int i) {
    return output_text = __real_sqlite3_column_text(stmt, i);
}

const void* __wrap_sqlite3_column_blob(sqlite3_stmt* stmt, int i) {
    return output_blob = __real_sqlite3_column_blob(stmt, i);
}
}

int main() {
    sqlite::Connection db;
    const std::vector<std::tuple<std::string, sqlite::Blob>> batch{
        {std::string(65536, 'x'), sqlite::Blob(65536, 42)}};
    const auto& text = std::get<0>(batch.front());
    const auto& blob = std::get<1>(batch.front());
    input_text = text.data();
    input_blob = blob.data();
    db.execute("CREATE TABLE t(s TEXT, b BLOB)");
    db.executemany("INSERT INTO t VALUES(?, ?)", batch);
    db.execute("INSERT INTO t VALUES(?, ?)", text, blob);
    db.execute("INSERT INTO t VALUES(?, ?)", std::string_view(text),
               sqlite::BlobView{blob.data(), blob.size()});
    const std::string_view bytes(text.data() + 1, text.size() - 1);
    input_blob = bytes.data();
    db.execute("INSERT INTO t VALUES(?, ?)", text, sqlite::as_blob(bytes));
    db.execute("INSERT INTO t VALUES(?, ?)", std::optional{std::string_view(text)},
               std::optional{sqlite::as_blob(bytes)});

    int rows = 0;
    db.for_each<std::string_view, std::string_view>(
        "SELECT s, b FROM t ORDER BY rowid", [&](std::string_view s, std::string_view b) {
            borrowed &= s.data() == reinterpret_cast<const char*>(output_text);
            borrowed &= b.data() == output_blob && s.size() == text.size();
            borrowed &= b.size() == (rows < 3 ? blob.size() : bytes.size());
            ++rows;
        });

    if (!borrowed || text_binds != 5 || blob_binds != 5 || rows != 5) {
        std::cerr << "Unexpected copy or missing observation at the SQLite API boundary\n";
        return 1;
    }
    std::cout << "Verified 10 borrowed inputs and 10 borrowed result columns\n";
}
