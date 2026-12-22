#include <exception>
#include <iostream>

namespace test {
void run();
}

int main() {
    try {
        test::run();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
