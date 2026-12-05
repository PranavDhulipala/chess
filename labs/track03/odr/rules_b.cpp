// ODR lab. ...and this one from the new header: queens got more valuable.
// Same name, same signature, different body: an ODR violation. The program
// is ill-formed, no diagnostic required.

inline int piece_value(char piece) {
    switch (piece) {
        case 'Q': return 10;
        case 'R': return 5;
        default: return 1;
    }
}

int queen_value_seen_by_b() { return piece_value('Q'); }
