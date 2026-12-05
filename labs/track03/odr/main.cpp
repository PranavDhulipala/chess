// ODR lab: see docs/labs/track03.md.
#include <iostream>

int queen_value_seen_by_a();  // rules_a.cpp: "a queen is worth 9"
int queen_value_seen_by_b();  // rules_b.cpp: "a queen is worth 10"

int main() {
    std::cout << "rules_a.cpp thinks a queen is worth " << queen_value_seen_by_a() << '\n'
              << "rules_b.cpp thinks a queen is worth " << queen_value_seen_by_b() << '\n';
}
