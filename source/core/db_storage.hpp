// Box/slot state management shared by the save and the bank.
//
// Every move is a swap between two slots, done in one step. "Picking up" a Pokemon in the
// UI only remembers where it came from; nothing changes until it is placed, so a
// Pokemon can never be lost or duplicated.
#pragma once

#include "core/db_bank.hpp"
#include "core/db_save.hpp"

#include <string>
#include <vector>

namespace db
{
    enum class Pane : uint8_t
    {
        Save,
        Bank,
    };

    struct SlotRef
    {
        Pane pane = Pane::Bank;
        int box   = 0;
        int slot  = 0;

        bool operator==(const SlotRef&) const = default;
    };

    class Storage
    {
    public:
        Storage(Bank& bank, SaveSource* save) : bank(bank), save(save) {}

        [[nodiscard]] bool hasPane(Pane p) const { return p == Pane::Bank || save != nullptr; }
        [[nodiscard]] int boxCount(Pane p) const;
        [[nodiscard]] Box& box(Pane p, int i);
        [[nodiscard]] Slot& at(const SlotRef& r);
        [[nodiscard]] bool paneReadOnly(Pane p, std::string* why = nullptr) const;
        // Whether a Pokemon of this format may live in the pane (format only).
        [[nodiscard]] bool accepts(Pane p, PkxFormat f, std::string* why = nullptr) const;
        // Whether this exact Pokemon may be written into the pane with its bytes unchanged:
        // the format check plus SaveSource::canHold (Gen 1/2 language family).
        [[nodiscard]] bool accepts(Pane p, const Slot& s, std::string* why = nullptr) const;

        // Exchanges the contents of two slots (either may be empty). Validates both
        // directions first; on failure nothing is changed and `why` says what was wrong.
        bool swap(const SlotRef& a, const SlotRef& b, std::string& why);

        // Moves several Pokemon in one step: from[i] goes to to[i]. Every target must be
        // empty or itself one of the sources (so a group can shift over its own spots).
        // All checks run first; either every Pokemon moves or none does.
        bool moveGroup(const std::vector<SlotRef>& from, const std::vector<SlotRef>& to,
            std::string& why);

        // Completes a trade on this side: the Pokemon at `where` must still be exactly
        // `outgoing` (what was offered), and is replaced by `incoming`. All checks first.
        // Transfers: either side may be empty (an empty `outgoing` means this side offered
        // an empty slot to receive into; an empty `incoming` empties the sender's slot).
        bool tradeReplace(const SlotRef& where, const Slot& outgoing, const Slot& incoming,
            std::string& why);
        // The same for a whole box, slot by slot: every slot must still be exactly
        // outgoing[i], and every incoming[i] must fit there. All checks run first; either the
        // whole box is replaced or nothing changes.
        bool tradeReplaceBox(Pane p, int box, const std::vector<Slot>& outgoing,
            const std::vector<Slot>& incoming, std::string& why);
        // While trading: could `incoming` land where my offer comes from? One slot at
        // `where`, or (wholeBox) the whole box `where.box`, matched by slot. Slots where
        // nothing moves are skipped.
        [[nodiscard]] bool canReceive(const SlotRef& where, bool wholeBox,
            const std::vector<Slot>& incoming, std::string& why);
        // Puts a converted Pokemon in place of the one it was made from. `before` must still
        // be exactly what's in the slot. (The caller archives the original first.)
        bool replaceConverted(
            const SlotRef& where, const Slot& before, const Slot& after, std::string& why);

        // Up to `count` empty, writable slots in a pane, scanning from `startBox` and
        // wrapping around. Returns fewer if the pane doesn't have room.
        [[nodiscard]] std::vector<SlotRef> findEmpty(Pane p, int count, int startBox);

        [[nodiscard]] bool dirty() const;

    private:
        void markDirty(const SlotRef& r);
        // Archives a Pokemon about to move from the game save into the bank (db_originals).
        bool archiveIntoBank(const Slot& s, std::string& why);

        Bank& bank;
        SaveSource* save;
    };
}
