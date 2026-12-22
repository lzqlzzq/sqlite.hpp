#pragma once

#include <sqlite_cpp/database.hpp>

namespace test {

using sqlite::Blob;
using sqlite::BlobView;
using sqlite::Connection;
using sqlite::SqliteError;
using std::optional;
using std::string;
using std::string_view;

#define CHECK(...)                                                                                     \
    do {                                                                                               \
        if (!(__VA_ARGS__))                                                                            \
            throw std::runtime_error(std::string(__FILE__) + ":" + std::to_string(__LINE__) +          \
                                     " failed: " #__VA_ARGS__);                                        \
    } while (false)

template <class F>
SqliteError expect_error(int code, string_view fragment, F&& run) {
    try {
        run();
    } catch (const SqliteError& error) {
        CHECK(error.code() == code);
        CHECK(string_view(error.what()).find(fragment) != string_view::npos);
        return error;
    }
    throw std::runtime_error("Expected SqliteError containing " + string(fragment));
}

template <class T, class... Args>
T scalar(Connection& db, string_view sql, const Args&... args) {
    auto result = db.execute<T>(sql, args...);
    CHECK(result.size() == 1);
    return std::get<0>(std::move(result.front()));
}

void run();

} // namespace test
