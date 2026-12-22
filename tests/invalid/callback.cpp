#include <sqlite.hpp>

int main() {
    sqlite::Connection db;
    db.for_each<int>("SELECT 1", [](std::string) {});
}
