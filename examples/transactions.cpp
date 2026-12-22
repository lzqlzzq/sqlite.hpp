#include <sqlite_cpp/database.hpp>

#include <array>
#include <iostream>
#include <string_view>
#include <utility>

int main() {
    try {
        sqlite::Connection db;
        db.execute("CREATE TABLE stock(sku TEXT UNIQUE, units INTEGER NOT NULL)");
        const auto insert = "INSERT INTO stock VALUES(?, ?)";

        auto tx = db.transaction();
        db.execute(insert, "A", 4);
        // The second row conflicts. The batch rolls back to its savepoint.
        const std::array<std::pair<std::string_view, int>, 2> batch{{{"B", 3}, {"A", 9}}};
        try {
            db.executemany(insert, batch);
        } catch (const sqlite::SqliteError& error) {
            if (error.extended_code() != SQLITE_CONSTRAINT_UNIQUE) throw;
            std::cout << "Rejected batch. " << error.what() << '\n';
        }

        db.execute(insert, "C", 2);
        tx.commit();

        db.for_each<std::string_view, int>(
            "SELECT sku, units FROM stock ORDER BY sku",
            [](std::string_view sku, int units) { std::cout << sku << " " << units << '\n'; });
    } catch (const sqlite::SqliteError& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
