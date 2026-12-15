#include "core/db_storage.hpp"
#include "core/db_originals.hpp"

#include <algorithm>
#include <utility>

namespace db
{
    int Storage::boxCount(Pane p) const
    {
        return p == Pane::Bank ? bank.boxCount() : (save ? save->boxCount() : 0);
    }

    Box& Storage::box(Pane p, int i)
    {
        return p == Pane::Bank ? bank.box(i) : save->box(i);
    }

    Slot& Storage::at(const SlotRef& r)
    {
        return box(r.pane, r.box).slots[r.slot];
    }

    bool Storage::paneReadOnly(Pane p, std::string* why) const
    {
        if (p == Pane::Bank && bank.readOnly())
        {
            if (why) *why = bank.readOnlyReason();
            return true;
        }
        if (p == Pane::Save && (!save || save->readOnly()))
        {
            if (why) *why = save ? save->readOnlyReason() : "No save loaded";
            return true;
        }
        return false;
    }

    bool Storage::accepts(Pane p, PkxFormat f, std::string* why) const
    {
        if (f > MAX_FORMAT_HERE)
        {
            if (why) *why = std::string(formatName(f)) + " can't be stored on this system";
            return false;
        }
        if (f == PkxFormat::Empty || p == Pane::Bank)
        {
            return true; // the bank holds every generation side by side
        }
        if (save && f == save->format())
        {
            return true;
        }
        if (why)
        {
            *why = std::string(formatName(f)) + " can't go into a " +
                   formatName(save ? save->format() : PkxFormat::Empty) + " save";
        }
        return false;
    }

    bool Storage::accepts(Pane p, const Slot& s, std::string* why) const
    {
        if (s.empty() || p == Pane::Bank)
        {
            return true;
        }
        if (!accepts(p, s.format, why))
        {
            return false;
        }
        // Same generation is not always enough: a Gen 1/2 record from the other language
        // family would have its names rewritten by PKSM-Core on the way in.
        std::string reason;
        if (!save->canHold(s, reason))
        {
            if (why) *why = reason;
            return false;
        }
        return true;
    }

    bool Storage::swap(const SlotRef& a, const SlotRef& b, std::string& why)
    {
        if (a == b)
        {
            return true;
        }
        if (!hasPane(a.pane) || !hasPane(b.pane))
        {
            why = "No save loaded";
            return false;
        }
        if (paneReadOnly(a.pane, &why) || paneReadOnly(b.pane, &why))
        {
            return false;
        }

        Slot& sa = at(a);
        Slot& sb = at(b);
        if (!sa.writable() || !sb.writable())
        {
            why = "That slot is locked or damaged";
            return false;
        }
        if (!accepts(b.pane, sa, &why) || !accepts(a.pane, sb, &why))
        {
            return false;
        }
        // Whatever goes from a game save into the bank is archived first.
        if ((a.pane == Pane::Save && b.pane == Pane::Bank && !archiveIntoBank(sa, why)) ||
            (b.pane == Pane::Save && a.pane == Pane::Bank && !archiveIntoBank(sb, why)))
        {
            return false;
        }

        std::swap(sa, sb);
        markDirty(a);
        markDirty(b);
        return true;
    }

    bool Storage::archiveIntoBank(const Slot& s, std::string& why)
    {
        const std::string source = save ? "From " + save->gameName() : "From a game save";
        if (!originals::archive(s, source))
        {
            why = "Couldn't copy it to the originals archive on the SD card; nothing moved";
            return false;
        }
        return true;
    }

    bool Storage::moveGroup(
        const std::vector<SlotRef>& from, const std::vector<SlotRef>& to, std::string& why)
    {
        if (from.size() != to.size() || from.empty())
        {
            why = "Nothing to move";
            return false;
        }
        auto contains = [](const std::vector<SlotRef>& v, const SlotRef& r)
        { return std::find(v.begin(), v.end(), r) != v.end(); };

        // ---- validate everything before touching anything
        for (size_t i = 0; i < from.size(); i++)
        {
            const SlotRef& a = from[i];
            const SlotRef& b = to[i];
            if (!hasPane(a.pane) || !hasPane(b.pane))
            {
                why = "No save loaded";
                return false;
            }
            if (paneReadOnly(a.pane, &why) || paneReadOnly(b.pane, &why))
            {
                return false;
            }
            for (size_t j = 0; j < i; j++)
            {
                if (from[j] == a || to[j] == b)
                {
                    why = "Internal error: duplicate slot in group";
                    return false;
                }
            }
            const Slot& src = at(a);
            const Slot& dst = at(b);
            if (!src.movable())
            {
                why = "A Pokemon in the group is locked or damaged";
                return false;
            }
            if (!dst.writable() || (!dst.empty() && !contains(from, b)))
            {
                why = "Not enough empty spots there";
                return false;
            }
            if (!accepts(b.pane, src, &why))
            {
                return false;
            }
        }
        // Whatever goes from a game save into the bank is archived first.
        for (size_t i = 0; i < from.size(); i++)
        {
            if (from[i].pane == Pane::Save && to[i].pane == Pane::Bank &&
                !archiveIntoBank(at(from[i]), why))
            {
                return false;
            }
        }

        // ---- copy out, clear the sources, then place: no Pokemon is ever in two slots
        std::vector<Slot> moving;
        moving.reserve(from.size());
        for (const SlotRef& a : from)
        {
            moving.push_back(at(a));
        }
        for (const SlotRef& a : from)
        {
            at(a) = Slot{};
            markDirty(a);
        }
        for (size_t i = 0; i < to.size(); i++)
        {
            at(to[i]) = moving[i];
            markDirty(to[i]);
        }
        return true;
    }

    bool Storage::tradeReplace(
        const SlotRef& where, const Slot& outgoing, const Slot& incoming, std::string& why)
    {
        if (!hasPane(where.pane) || paneReadOnly(where.pane, &why))
        {
            if (why.empty()) why = "No save loaded";
            return false;
        }
        Slot& s = at(where);
        if (s.format != outgoing.format || s.length != outgoing.length ||
            !std::equal(s.data.begin(), s.data.begin() + s.length, outgoing.data.begin()))
        {
            why = "The offered Pokemon is no longer in its slot";
            return false;
        }
        // A transfer's receiving side offered an empty slot: it only has to be writable
        // (not locked or damaged). A Pokemon being sent must be movable.
        const bool slotOk = outgoing.empty() ? s.writable() : s.movable();
        if (!slotOk || !accepts(where.pane, incoming, &why))
        {
            if (why.empty()) why = "That slot can't take the received Pokemon";
            return false;
        }
        s       = incoming; // empty when this side sent a Pokemon as a transfer
        s.flags = 0;
        markDirty(where);
        return true;
    }

    bool Storage::tradeReplaceBox(Pane p, int box, const std::vector<Slot>& outgoing,
        const std::vector<Slot>& incoming, std::string& why)
    {
        if (!hasPane(p) || paneReadOnly(p, &why))
        {
            if (why.empty()) why = "No save loaded";
            return false;
        }
        if (box < 0 || box >= boxCount(p) || outgoing.size() != (size_t)BOX_SLOTS ||
            incoming.size() != (size_t)BOX_SLOTS)
        {
            why = "Not a whole box";
            return false;
        }
        // Check every slot before changing any.
        for (int i = 0; i < BOX_SLOTS; i++)
        {
            const Slot& s   = this->box(p, box).slots[i];
            const Slot& out = outgoing[i];
            const Slot& in  = incoming[i];
            if (s.format != out.format || s.length != out.length ||
                !std::equal(s.data.begin(), s.data.begin() + s.length, out.data.begin()))
            {
                why = "Slot " + std::to_string(i + 1) + " changed since it was offered";
                return false;
            }
            if (out.empty() && in.empty())
            {
                continue; // nothing moves here (also fine for a locked slot)
            }
            const bool slotOk = out.empty() ? s.writable() : s.movable();
            std::string reason;
            if (!slotOk || !accepts(p, in, &reason))
            {
                why = "Slot " + std::to_string(i + 1) + ": " +
                      (reason.empty() ? std::string("can't take the received Pokemon") : reason);
                return false;
            }
        }
        for (int i = 0; i < BOX_SLOTS; i++)
        {
            if (outgoing[i].empty() && incoming[i].empty())
            {
                continue;
            }
            Slot& s = this->box(p, box).slots[i];
            s       = incoming[i];
            s.flags = 0;
            markDirty(SlotRef{p, box, i});
        }
        return true;
    }

    bool Storage::canReceive(
        const SlotRef& where, bool wholeBox, const std::vector<Slot>& incoming, std::string& why)
    {
        if (!hasPane(where.pane) || paneReadOnly(where.pane, &why))
        {
            if (why.empty()) why = "No save loaded";
            return false;
        }
        const size_t n = wholeBox ? (size_t)BOX_SLOTS : 1;
        if (incoming.size() != n)
        {
            why = wholeBox ? "They offered one slot" : "They offered a whole box";
            return false;
        }
        for (size_t i = 0; i < n; i++)
        {
            const SlotRef target = wholeBox ? SlotRef{where.pane, where.box, (int)i} : where;
            const Slot& here     = at(target);
            const Slot& in       = incoming[i];
            if (here.empty() && in.empty())
            {
                continue; // nothing moves here
            }
            const std::string prefix = wholeBox ? "Slot " + std::to_string(i + 1) + ": " : "";
            if (!(here.empty() ? here.writable() : here.movable()))
            {
                why = prefix + "can't take a Pokemon";
                return false;
            }
            std::string reason;
            if (!accepts(where.pane, in, &reason))
            {
                why = prefix + reason;
                return false;
            }
        }
        return true;
    }

    bool Storage::replaceConverted(
        const SlotRef& where, const Slot& before, const Slot& after, std::string& why)
    {
        if (!hasPane(where.pane) || paneReadOnly(where.pane, &why))
        {
            if (why.empty()) why = "No save loaded";
            return false;
        }
        Slot& s = at(where);
        if (s.format != before.format || s.length != before.length || s.data != before.data)
        {
            why = "That slot changed; nothing was converted";
            return false;
        }
        if (!s.movable() || after.empty() || !accepts(where.pane, after, &why))
        {
            if (why.empty()) why = "That slot can't take the converted Pokemon";
            return false;
        }
        s       = after;
        s.flags = 0;
        markDirty(where);
        return true;
    }

    std::vector<SlotRef> Storage::findEmpty(Pane p, int count, int startBox)
    {
        std::vector<SlotRef> out;
        const int boxes = boxCount(p);
        for (int n = 0; n < boxes && (int)out.size() < count; n++)
        {
            const int b = (startBox + n) % boxes;
            for (int s = 0; s < BOX_SLOTS && (int)out.size() < count; s++)
            {
                const Slot& slot = box(p, b).slots[s];
                if (slot.empty() && slot.writable())
                {
                    out.push_back(SlotRef{p, b, s});
                }
            }
        }
        return out;
    }

    void Storage::markDirty(const SlotRef& r)
    {
        box(r.pane, r.box).dirty[r.slot] = true;
        if (r.pane == Pane::Bank)
        {
            bank.markDirty();
        }
    }

    bool Storage::dirty() const
    {
        return bank.dirty() || (save && save->dirty());
    }
}
