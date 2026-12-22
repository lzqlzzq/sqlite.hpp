#include <sqlite_cpp/database.hpp>

int read_value(sqlite::Connection& db);

int main() {
    sqlite::Connection db;
    db.execute("CREATE TABLE test(value INTEGER); INSERT INTO test VALUES(?)", 42);
    return read_value(db) == 42 ? 0 : 1;
}
