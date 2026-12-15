// Local Wi-Fi trade protocol between two systems running Devious Bank (over db_net).
//
// Flow
//   1. Host waits (broadcasting a beacon); guest browses, picks the host, connects.
//      Both send HELLO (protocol version + trainer name).
//   2. Each side OFFERs either one slot or a whole box (30 slots, matched by position: my
//      slot 1 goes to their slot 1, and so on). A slot is a Pokemon's raw decrypted bytes
//      (the same record a bank slot holds) or EMPTY, meaning "send me a Pokemon here" - so a
//      single empty slot is a one-way transfer, and a box can send, receive or both. The
//      receiver validates every Pokemon (format, length, parse, checksum) and checks it could
//      take each one where it would land (generation rules). Both sides must offer the same
//      kind (slot or box), and offers where nothing moves can't be confirmed.
//   3. Each side CONFIRMs the pair it sees: CONFIRM carries the ids of both offers, so a
//      confirmation only counts for that exact pair. An offer's id is CRC32 of its bytes
//      plus a per-offer counter, so re-offering the same Pokemon is still a new pair.
//      A confirmation can't be taken back; the only way out is to change or withdraw the
//      offer, which makes a new pair and clears both confirmations. (This is what stops a
//      stale READY still on the wire from ever matching a later pair.)
//   4. When a side holds both confirmations for the same pair it LOCKS: it writes both
//      Pokemon to the trade log on the SD card, then sends READY(pair). A locked side can't
//      change its offer. A side commits only when it is locked AND has the partner's
//      READY for the same pair, so a late offer change can never make the two sides
//      commit different trades.
//   5. On commit the UI puts the received slot(s) where its offer came from - all of a box
//      or none of it - and saves.
//
// The trade log (<root>/trades/<time>/sent.pkN + received.pkN, or sent_NN / received_NN
// numbered by box slot for a box; root per db_fs.hpp) exists because no network protocol can
// make two machines commit atomically: if the link drops in the instant between the two
// READYs, one side may commit and the other not. Whatever happens, every Pokemon that moves
// is on the SD card of each system that locked, as standard .pkN files.
#pragma once

#include "core/db_fs.hpp"
#include "core/db_net.hpp"
#include "core/db_slot.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace db::trade
{
    // 2: empty offers (transfers) and room names. 3: box offers. 4: PK8/PK9, HELLO says the
    // newest format each side can hold, and messages up to net::MAX_PAYLOAD = 16 KB. Older
    // builds refuse a newer partner with "a different version of Devious Bank" instead of
    // misreading its offers.
    inline constexpr uint16_t PROTOCOL_VERSION = 4;
    using fs::TRADE_LOG_DIR; // <root>/trades (db_fs.hpp)
    // Longest room name sent in the beacon (bytes of UTF-8; net::Beacon's limit).
    inline constexpr size_t ROOM_NAME_MAX = 32;

    // The last room name used for hosting, kept in <root>/room.txt ("" if none yet).
    [[nodiscard]] std::string loadRoomName();
    void saveRoomName(const std::string& name);

    enum MsgType : uint8_t
    {
        MSG_HELLO     = 1, // u16 version, u8 nameLen, name, u8 newest format this side holds
        MSG_OFFER     = 2, // u8 count (1 = one slot, 30 = a box), u8 0, u32 offer counter,
                           // then per slot: u8 format, u8 0, u16 length, data[length]
                           //   format 0 (empty) with length 0: an empty slot to receive into
        MSG_WITHDRAW  = 3, // -
        MSG_CONFIRM   = 4, // u32 id(sender's offer), u32 id(receiver's offer)
        // 5 was UNCONFIRM: removed on purpose (confirmations are final for a pair)
        MSG_READY     = 6, // same payload as CONFIRM
        MSG_BYE       = 7, // -
        MSG_PING      = 8, // - (heartbeat every 2 s; 15 s of silence ends the session)
        MSG_SAVING    = 9, // - (sender is about to block on a long save: the receiver allows
                           //    90 s of silence until the sender's next message)
        // Unknown types are ignored, so older builds simply don't extend their limit.
    };

    // What one side offers: one slot, or BOX_SLOTS slots (a whole box, in slot order).
    using Offer = std::vector<Slot>;

    [[nodiscard]] inline bool isBox(const Offer& o) { return o.size() == (size_t)BOX_SLOTS; }
    // Pokemon in the offer (empty slots don't count).
    [[nodiscard]] int pokemonCount(const Offer& o);
    // Same size and the same bytes in every slot.
    [[nodiscard]] bool sameOffer(const Offer& a, const Offer& b);

    class Session
    {
    public:
        enum class Role
        {
            Host,
            Guest,
        };
        enum class Phase
        {
            Waiting,    // host: waiting for a partner; guest: browsing for hosts
            Connecting, // TCP connect / waiting for HELLO
            Trading,    // connected, choosing and confirming offers
            Committed,  // both READY for the same pair: the UI must apply, then completeCommit()
            Ended,      // left, disconnected or failed: see endReason()
        };

        // Returns null (and sets err) if Wi-Fi isn't available. `roomName` is what browsing
        // systems see in their list (cut to ROOM_NAME_MAX bytes); `myName` is the trainer
        // name the partner sees once connected.
        static std::unique_ptr<Session> host(
            const std::string& myName, const std::string& roomName, std::string& err);
        static std::unique_ptr<Session> browse(const std::string& myName, std::string& err);
        ~Session();

        // Guest: connect to a host found by browsing, or typed in by hand.
        bool join(const std::string& ip, std::string& err);
        // Pumps the network and runs the protocol. Call once per frame.
        void update();
        // Says goodbye (if connected) and closes everything. Phase becomes Ended.
        void leave();
        // Call right after the main loop was blocked for a while (a save, the HOME menu):
        // restarts the heartbeat clocks and pings the partner at once, so neither side
        // takes the stall for a lost partner.
        void touch();
        // Call right BEFORE a call that may block for a long time (saving to the SD card or
        // a cartridge): tells the partner to wait up to 90 s for us instead of 15 s.
        void announceLongPause();

        [[nodiscard]] Role role() const { return myRole; }
        [[nodiscard]] Phase phase() const { return state; }
        [[nodiscard]] const std::string& endReason() const { return reason; }
        [[nodiscard]] const std::string& partnerName() const { return partner; }
        // The newest format the partner can hold (PK7 for a 3DS): offers to it must not
        // contain anything newer - convert first (db_convert).
        [[nodiscard]] PkxFormat partnerMaxFormat() const { return partnerMax; }
        [[nodiscard]] std::string localIp() const { return net::localIp(); }
        [[nodiscard]] const std::vector<net::Peer>& peers() const;

        [[nodiscard]] const std::string& roomName() const { return room; }

        // ---- Offers (only while Trading and not locked)
        // One slot (a Pokemon to trade or send, or an empty slot to receive a transfer into),
        // or a whole box. `acceptCheck` answers: could `incoming` (the partner's offer, same
        // size as mine) go where my offer comes from, slot by slot? Called whenever either
        // offer changes, and only when both offers are the same kind.
        void setAcceptCheck(std::function<bool(const Offer& incoming, std::string& why)> f);
        bool offer(const Slot& mine, std::string& why);
        bool offerBox(const Offer& box, std::string& why); // exactly BOX_SLOTS slots
        void withdraw();
        // Confirm the current pair. False (with why) if there's nothing to confirm or the
        // partner's offer can't be received here. Final for this pair: to back out, withdraw.
        bool confirm(std::string& why);

        [[nodiscard]] const std::optional<Offer>& myOffer() const { return mine; }
        [[nodiscard]] const std::optional<Offer>& partnerOffer() const { return theirs; }
        [[nodiscard]] bool partnerOfferOk() const { return theirsOk; }
        [[nodiscard]] const std::string& partnerOfferProblem() const { return theirsProblem; }
        [[nodiscard]] bool myConfirmed() const { return iConfirmed; }
        [[nodiscard]] bool partnerConfirmed() const { return theyConfirmed; }
        [[nodiscard]] bool locked() const { return isLocked; }
        // Folder of the trade log written when this trade locked.
        [[nodiscard]] const std::string& tradeLogPath() const { return logPath; }

        // After the UI has applied a Committed trade (or failed to): back to Trading with no
        // offers, ready for another trade.
        void completeCommit();

    private:
        Session() = default;
        void handle(const net::Message& m);
        void sendHello();
        void resetConfirmations();
        void reevaluatePartnerOffer();
        void tryLock();
        void tryCommit();
        void end(const std::string& why);
        bool sendOffer(Offer o, std::string& why);
        // Gives queued bytes up to `ms` to leave (bounded wait while pendingSend()).
        void flushOutgoing(uint64_t ms);
        [[nodiscard]] uint32_t crcMine() const;
        [[nodiscard]] uint32_t crcTheirs() const;

        Role myRole = Role::Host;
        Phase state = Phase::Waiting;
        std::string myName, room, partner, reason, logPath;

        std::unique_ptr<net::Beacon> beacon;
        std::unique_ptr<net::Discovery> discovery;
        net::Connection conn;
        bool helloSent = false, helloReceived = false;

        std::function<bool(const Offer&, std::string&)> acceptCheck;
        std::optional<Offer> mine, theirs;
        uint32_t mineCounter = 0, theirsCounter = 0; // per-offer counters (part of the id)
        uint32_t nextCounter = 0;
        bool theirsOk = false;
        std::string theirsProblem;
        bool iConfirmed = false, theyConfirmed = false;
        bool isLocked = false, partnerReady = false;
        std::string partnerLeft; // BYE that arrived after commit; ends the session afterwards
        uint64_t lastPingSent = 0, lastHeard = 0; // heartbeat (platform::nowMs ms)
        bool partnerSaving = false; // got MSG_SAVING, nothing since: allow the long silence
        PkxFormat partnerMax = PkxFormat::PK7; // from HELLO
    };
}
