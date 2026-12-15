// Switch build: no game saves yet. The Switch app is a bank and a trading station for
// Gen 1-7 Pokemon; Switch games (Gen 8-9) need a new bank format and will be added later.
// These definitions exist so the shared storage code links. No SaveSource is ever created
// on Switch (open() always fails), so none of its members can be reached.
#include "core/db_save.hpp"

namespace db
{
    std::vector<SaveLocation> scanSaves() { return {}; }

    std::unique_ptr<SaveSource> SaveSource::open(const SaveLocation&, std::string& err)
    {
        err = "Game saves aren't supported on Switch yet";
        return nullptr;
    }

    std::string SaveSource::gameName() const { return "?"; }

    bool SaveSource::canHold(const Slot&, std::string& why) const
    {
        why = "No game save on Switch";
        return false;
    }

    bool SaveSource::dirty() const { return false; }

    bool SaveSource::commit(std::string& err)
    {
        err = "Game saves aren't supported on Switch yet";
        return false;
    }
}
