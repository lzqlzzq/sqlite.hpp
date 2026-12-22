#include <sqlite_cpp/database.hpp>

int main() {
    sqlite::Connection db;
    db.execute("SELECT ?", std::vector<int>{1});
}
