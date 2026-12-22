#include <sqlite.hpp>

#include <iostream>
#include <string_view>

int main() {
    try {
        sqlite::Connection db;
        db.execute("CREATE TABLE items(id INTEGER PRIMARY KEY, name TEXT NOT NULL)");
        auto insert = db.prepare("INSERT INTO items VALUES(?, ?)");
        auto tx = db.transaction();
        insert.execute(1, "nut");
        insert.execute(2, "bolt");
        tx.commit();

        auto find = db.prepare("SELECT name FROM items WHERE id = ?");
        auto print = [](std::string_view name) { std::cout << name << '\n'; };
        find.for_each<std::string_view>(print, 1);
        // This table contains only non-null TEXT values from the inserts above.
        find.for_each<std::string_view>(sqlite::unchecked, print, 2);
    } catch (const sqlite::SqliteError& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
