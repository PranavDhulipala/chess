// ODR lab. Imagine this definition came from an old copy of a header.
//
// `inline` allows a function to be defined in many translation units, on
// one condition: every definition is token-for-token the same (the One
// Definition Rule). The linker keeps ONE copy of piece_value and throws the
// others away, without checking that they agree.

inline int piece_value(char piece) {
    switch (piece) {
        case 'Q': return 9;
        case 'R': return 5;
        default: return 1;
    }
}

int queen_value_seen_by_a() { return piece_value('Q'); }
