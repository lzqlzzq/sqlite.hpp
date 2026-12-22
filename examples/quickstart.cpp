#include <sqlite_cpp/database.hpp>

#include <iostream>
#include <string>

int main() {
    try {
        sqlite::Connection db;
        db.execute("CREATE TABLE notes(id INTEGER PRIMARY KEY, title TEXT NOT NULL)");
        db.execute("INSERT INTO notes(title) VALUES(?)", "First note");

        auto rows =
            db.execute<int, std::string>("SELECT id, title FROM notes WHERE id >= ? ORDER BY id", 1);
        for (const auto& [id, title] : rows) {
            std::cout << id << " " << title << '\n';
        }
    } catch (const sqlite::SqliteError& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
