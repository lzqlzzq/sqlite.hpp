#include <sqlite.hpp>

int main() {
    sqlite::Connection db;
    db.executemany("SELECT ?", std::vector<int>{1, 2});
}
