// The originals archive: the exact bytes of every Pokemon the first time it arrives in
// Devious Bank, kept forever in a private folder on the SD card:
//
//   <root>/.originals/<sha256>.pkN   one file per distinct Pokemon (named by the SHA-256 of
//                                    its bytes, so the same Pokemon is never stored twice)
//   <root>/.originals/index.txt      one line per archived Pokemon: when, where it came
//                                    from, file name, species
//
// Snapshots are taken when a Pokemon moves from a game save into the bank, when one is
// received in a trade or transfer, once for everything already in the bank (sweepOnce),
// and always right before a conversion (db_convert). The app only ever adds files here.
#pragma once

#include "core/db_bank.hpp"
#include "core/db_slot.hpp"

#include <string>
#include <vector>

namespace db::originals
{
    // Archives one Pokemon's bytes (no-op for an empty slot, or if already archived).
    // `source` says where it came from, e.g. "From HeartGold [DS Cart]".
    bool archive(const Slot& s, const std::string& source);
    // Archives several; returns how many couldn't be written.
    int archiveAll(const std::vector<Slot>& slots, const std::string& source);
    // Once per system: archives every Pokemon already in the bank, then leaves a marker so
    // it doesn't run again. If anything couldn't be written, no marker: it retries next
    // launch (already archived ones are skipped).
    bool sweepOnce(const Bank& bank, std::string& err);
}
