// One-way format conversion (Switch app only).
//
//   Up:   any Gen 1-7 Pokemon (or a PK8) -> PK9, along the official route PKSM-Core
//         implements (Gen 1/2 -> PK7 like Poke Transporter; Gen 3 -> 4 -> 5 -> 6 -> 7 like
//         Pal Park / Poke Transfer / Transporter; PK7 -> PK8 -> PK9 like HOME).
//   Down: PK8 / PK9 -> PK7, so it can go to a 3DS (the 3DS never holds anything newer).
//         PK9 -> PK8 is PKSM-Core's; PK8 -> PK7 is ours (PKSM-Core doesn't have it). It only
//         goes ahead when everything fits Gen 7 (species, form, moves, relearn moves,
//         ability, held item, ball); data Gen 7 has no place for is dropped, and fields a
//         Gen 7 game couldn't understand get safe Gen 7 values (see db_convert.cpp).
//
// Neither direction can be undone in the app. Callers archive the original bytes first
// (db_originals) - the converters themselves never touch storage.
// Converted Pokemon won't look like official transfers to Pokemon Bank / HOME.
#pragma once

#include "core/db_slot.hpp"

#include <string>

namespace db::convert
{
    // The trainer the conversion records as the one who transferred the Pokemon (the
    // "handling trainer"), and whose language / region Gen 1/2 transfers take. Set once,
    // kept in <root>/trainer.txt.
    struct Trainer
    {
        std::string name      = "Trainer";
        bool female           = false;
        uint8_t language      = 2;  // pksm::Language: 1 JPN, 2 ENG, 3 FRE, 4 ITA, 5 GER,
                                    // 7 SPA, 8 KOR, 9 CHS, 10 CHT
        uint8_t country       = 49; // Gen 6/7 geolocation codes (49 = USA)
        uint8_t subRegion     = 0;
        uint8_t consoleRegion = 1; // 0 JPN, 1 USA, 2 EUR, 4 CHN, 5 KOR, 6 TWN
    };

    // False if no profile has been saved yet (`out` then holds the defaults).
    bool loadTrainer(Trainer& out);
    bool saveTrainer(const Trainer& t);

    // `out` is the converted Pokemon. False (with why) if it can't be converted; `in` is
    // never changed.
    bool toPK9(const Slot& in, const Trainer& t, Slot& out, std::string& why);
    bool toPK7(const Slot& in, const Trainer& t, Slot& out, std::string& why);
}
