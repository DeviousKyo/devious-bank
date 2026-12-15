#include "core/db_trade.hpp"
#include "core/db_fs.hpp"
#include "core/db_originals.hpp"
#include "core/db_platform.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace db::trade
{
    namespace
    {
        void put16(std::vector<uint8_t>& v, uint16_t x)
        {
            v.push_back(x & 0xFF);
            v.push_back(x >> 8);
        }
        void put32(std::vector<uint8_t>& v, uint32_t x)
        {
            for (int i = 0; i < 4; i++) v.push_back((x >> (8 * i)) & 0xFF);
        }
        uint16_t get16(const uint8_t* p) { return p[0] | (p[1] << 8); }
        uint32_t get32(const uint8_t* p)
        {
            return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
        }

        // Identifies one offer: its slot count, the offering side's counter, and every slot's
        // format, length and bytes.
        uint32_t offerId(const Offer& o, uint32_t counter)
        {
            std::vector<uint8_t> v;
            v.push_back((uint8_t)o.size());
            put32(v, counter);
            for (const Slot& s : o)
            {
                v.push_back((uint8_t)s.format);
                put16(v, s.length);
                v.insert(v.end(), s.data.begin(), s.data.begin() + s.length);
            }
            return fs::crc32(v.data(), v.size());
        }

        // At most `max` bytes, cut on a UTF-8 character boundary (never half a character).
        std::string cutUtf8(const std::string& s, size_t max)
        {
            if (s.size() <= max)
            {
                return s;
            }
            size_t n = max;
            while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80) // s[n] continues a character
            {
                n--;
            }
            return s.substr(0, n);
        }

        const char* ext(PkxFormat f)
        {
            switch (f)
            {
                case PkxFormat::PK1: return "pk1";
                case PkxFormat::PK2: return "pk2";
                case PkxFormat::PK3: return "pk3";
                case PkxFormat::PK4: return "pk4";
                case PkxFormat::PK5: return "pk5";
                case PkxFormat::PK6: return "pk6";
                default:             return "pk7";
            }
        }

        // Rebuilds and checks one slot of a partner's offer, starting at p[pos] and advancing
        // pos past it. Never trusts the bytes: format, length, parse and checksum must all be
        // right. An empty slot (format 0, length 0) means "send me a Pokemon here".
        bool parseSlot(const std::vector<uint8_t>& p, size_t& pos, Slot& out, std::string& why)
        {
            if (p.size() - pos < 4)
            {
                why = "Bad offer from partner";
                return false;
            }
            const uint8_t fmt  = p[pos];
            const uint16_t len = get16(&p[pos + 2]);
            pos += 4;
            if (fmt == (uint8_t)PkxFormat::Empty)
            {
                if (len != 0)
                {
                    why = "Bad offer from partner";
                    return false;
                }
                out = Slot{};
                return true;
            }
            if (fmt > (uint8_t)PkxFormat::PK9)
            {
                why = "Partner sent Pokemon data this version can't read";
                return false;
            }
            if (fmt > (uint8_t)MAX_FORMAT_HERE)
            {
                // The partner should have converted it down first (it knows our limit from
                // HELLO); never take it here.
                why = std::string("Partner offered a ") + formatName((PkxFormat)fmt) +
                      ", which this system can't hold";
                return false;
            }
            if (fmt < (uint8_t)PkxFormat::PK1 || len > SLOT_DATA_MAX || p.size() - pos < len ||
                !validLength((PkxFormat)fmt, len))
            {
                why = "Partner sent Pokemon data this version can't read";
                return false;
            }
            Slot s;
            s.format = (PkxFormat)fmt;
            s.length = len;
            std::copy(p.begin() + pos, p.begin() + pos + len, s.data.begin());
            pos += len;

            std::unique_ptr<pksm::PKX> pk;
            try
            {
                pk = s.toPkx();
            }
            catch (...)
            {
            }
            if (!pk)
            {
                why = "Partner's Pokemon data is unreadable";
                return false;
            }
            // Same checks a save slot gets on load: species present, checksum good.
            const Slot check = Slot::fromPkx(*pk);
            if (check.empty() || (check.flags & SLOT_CORRUPT))
            {
                why = "Partner's Pokemon data is damaged";
                return false;
            }
            out = s;
            return true;
        }

        // A whole OFFER message: u8 count (1 or BOX_SLOTS), u8 0, u32 counter, then the slots.
        bool parseOffer(const net::Message& m, Offer& out, uint32_t& counter, std::string& why)
        {
            const auto& p = m.payload;
            if (p.size() < 6 || (p[0] != 1 && p[0] != BOX_SLOTS))
            {
                why = "Bad offer from partner";
                return false;
            }
            const int count = p[0];
            counter         = get32(&p[2]);
            Offer o(count);
            size_t pos = 6;
            for (int i = 0; i < count; i++)
            {
                if (!parseSlot(p, pos, o[i], why))
                {
                    if (count > 1) why = "Box slot " + std::to_string(i + 1) + ": " + why;
                    return false;
                }
            }
            if (pos != p.size())
            {
                why = "Bad offer from partner";
                return false;
            }
            out = std::move(o);
            return true;
        }
    }

    bool sameOffer(const Offer& a, const Offer& b)
    {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); i++)
        {
            if (a[i].format != b[i].format || a[i].length != b[i].length ||
                !std::equal(
                    a[i].data.begin(), a[i].data.begin() + a[i].length, b[i].data.begin()))
            {
                return false;
            }
        }
        return true;
    }

    int pokemonCount(const Offer& o)
    {
        int n = 0;
        for (const Slot& s : o) n += s.empty() ? 0 : 1;
        return n;
    }

    // ---- room name -----------------------------------------------------------------------

    std::string loadRoomName()
    {
        const std::string path = std::string(fs::ROOT_DIR) + "/room.txt";
        auto bytes             = fs::readFile(path, 256);
        if (!bytes)
        {
            return "";
        }
        std::string s(bytes->begin(), bytes->end());
        // One line of printable text; anything else (a damaged file) is dropped.
        s = s.substr(0, s.find_first_of("\r\n"));
        for (char c : s)
        {
            if ((uint8_t)c < 0x20)
            {
                return "";
            }
        }
        return cutUtf8(s, ROOM_NAME_MAX);
    }

    void saveRoomName(const std::string& name)
    {
        fs::mkdirs(fs::ROOT_DIR);
        const std::string s = cutUtf8(name, ROOM_NAME_MAX);
        // Best effort: a lost room name only means typing it again.
        (void)fs::writeFileAtomic(
            std::string(fs::ROOT_DIR) + "/room.txt", (const uint8_t*)s.data(), s.size());
    }

    // ---- construction ------------------------------------------------------------------

    std::unique_ptr<Session> Session::host(
        const std::string& myName, const std::string& roomName, std::string& err)
    {
        if (!net::available() && !net::start(err))
        {
            return nullptr;
        }
        if (net::localIp().empty())
        {
            err = "Not connected to Wi-Fi. Connect in System Settings first.";
            return nullptr;
        }
        std::unique_ptr<Session> s(new Session());
        s->myRole = Role::Host;
        s->myName = myName;
        s->room   = cutUtf8(roomName.empty() ? myName : roomName, ROOM_NAME_MAX);
        s->beacon = std::make_unique<net::Beacon>();
        if (!s->beacon->open() || !s->conn.listen(err))
        {
            if (err.empty()) err = "Couldn't start hosting";
            return nullptr;
        }
        s->state = Phase::Waiting;
        return s;
    }

    std::unique_ptr<Session> Session::browse(const std::string& myName, std::string& err)
    {
        if (!net::available() && !net::start(err))
        {
            return nullptr;
        }
        if (net::localIp().empty())
        {
            err = "Not connected to Wi-Fi. Connect in System Settings first.";
            return nullptr;
        }
        std::unique_ptr<Session> s(new Session());
        s->myRole    = Role::Guest;
        s->myName    = myName;
        s->discovery = std::make_unique<net::Discovery>();
        // If listening for beacons fails, joining by typed-in IP still works.
        s->discovery->open();
        s->state = Phase::Waiting;
        return s;
    }

    Session::~Session()
    {
        leave();
    }

    const std::vector<net::Peer>& Session::peers() const
    {
        static const std::vector<net::Peer> none;
        return discovery ? discovery->peers() : none;
    }

    bool Session::join(const std::string& ip, std::string& err)
    {
        if (myRole != Role::Guest || state != Phase::Waiting)
        {
            err = "Not browsing";
            return false;
        }
        if (!conn.connect(ip, err))
        {
            return false;
        }
        state = Phase::Connecting;
        return true;
    }

    void Session::leave()
    {
        if (conn.connected())
        {
            // Say goodbye, and give anything still queued (e.g. a READY that went out in
            // pieces) up to half a second to leave before the socket closes.
            conn.send(MSG_BYE, nullptr, 0);
            flushOutgoing(500);
        }
        conn.close();
        beacon.reset();
        discovery.reset();
        if (state != Phase::Ended)
        {
            state  = Phase::Ended;
            reason = reason.empty() ? "You left the trade" : reason;
        }
    }

    void Session::end(const std::string& why)
    {
        reason = why;
        conn.close();
        beacon.reset();
        discovery.reset();
        state = Phase::Ended;
    }

    void Session::flushOutgoing(uint64_t ms)
    {
        // poll() also reads, so this can queue partner messages in the inbox; they are only
        // handled by update(), never here.
        const uint64_t until = platform::nowMs() + ms;
        while (conn.connected() && conn.pendingSend() && platform::nowMs() < until)
        {
            conn.poll();
            platform::sleepMs(10);
        }
    }

    void Session::touch()
    {
        // Only the clocks and a PING: no protocol state changes, so this is safe in any
        // phase (also right after a commit, before or after completeCommit()).
        const uint64_t now = platform::nowMs();
        lastHeard          = now;
        lastPingSent       = now;
        if (conn.connected())
        {
            conn.send(MSG_PING, nullptr, 0);
        }
    }

    void Session::announceLongPause()
    {
        if (!conn.connected())
        {
            return;
        }
        // Tiny message: send() normally gets it out at once; the wait is for a full buffer.
        conn.send(MSG_SAVING, nullptr, 0);
        flushOutgoing(250);
    }

    // ---- per-frame -----------------------------------------------------------------------

    void Session::update()
    {
        if (state == Phase::Ended)
        {
            return;
        }
        if (state == Phase::Waiting && myRole == Role::Host && beacon)
        {
            beacon->tick(room);
        }
        if (discovery)
        {
            discovery->poll();
        }

        conn.poll();
        if (conn.connected())
        {
            if (state == Phase::Waiting) // host: a guest just connected
            {
                beacon.reset();
                state = Phase::Connecting;
            }
            if (!helloSent)
            {
                sendHello();
                lastHeard = platform::nowMs(); // start the silence clock at connect
            }
            const uint64_t now = platform::nowMs();
            if (now - lastPingSent >= 2000)
            {
                conn.send(MSG_PING, nullptr, 0);
                lastPingSent = now;
            }
        }
        // Any bytes that poll() just read count as hearing from the partner, even if they
        // don't make up a whole message yet (e.g. right after a long stall on our side).
        if (conn.lastReceiveTime() > lastHeard)
        {
            lastHeard = conn.lastReceiveTime();
        }
        // Read everything that arrived, even if the link just dropped: the partner's READY
        // may be among the last messages, and then this side must commit too so both sides
        // end up with the same trade.
        net::Message m;
        // Stop at a commit: later messages (e.g. the partner's next offer) wait in the inbox
        // until the UI has applied this trade, so they can't overwrite what is being applied.
        while (state != Phase::Ended && state != Phase::Committed && conn.receive(m))
        {
            lastHeard = platform::nowMs();
            handle(m);
            if (state == Phase::Trading)
            {
                tryCommit(); // a READY followed by BYE in one batch must still commit
            }
        }
        if (state == Phase::Trading)
        {
            if (conn.connected())
            {
                tryLock(); // never lock on a dead link: the partner couldn't get our READY
            }
            tryCommit();
        }
        // Heartbeat: a partner that loses power or Wi-Fi never closes the socket, so silence
        // is the only sign. Checked only AFTER the messages above were handled, so a stall
        // on our side can't end the session with the partner's READY still unread.
        // Never while locked: we've promised this trade, and the partner may already have
        // committed it. A BYE or a socket error still ends the session; the trade log
        // covers the rest. (Committed waits for the UI, which then calls touch().)
        if (conn.connected() && state != Phase::Ended && state != Phase::Committed && !isLocked)
        {
            const uint64_t limit = partnerSaving ? 90000 : 15000;
            if (platform::nowMs() - lastHeard > limit)
            {
                end("Lost contact with your partner");
                return;
            }
        }
        if (conn.failed() && state != Phase::Committed && state != Phase::Ended)
        {
            end(conn.error().empty() ? "Connection lost" : conn.error());
        }
    }

    void Session::sendHello()
    {
        std::vector<uint8_t> p;
        put16(p, PROTOCOL_VERSION);
        const std::string name = myName.substr(0, 16);
        p.push_back((uint8_t)name.size());
        p.insert(p.end(), name.begin(), name.end());
        p.push_back((uint8_t)MAX_FORMAT_HERE); // what the partner may send us
        conn.send(MSG_HELLO, p.data(), (uint16_t)p.size());
        helloSent = true;
    }

    void Session::handle(const net::Message& m)
    {
        // The long-silence allowance lasts until the partner's next message of any kind.
        partnerSaving = m.type == MSG_SAVING;
        switch (m.type)
        {
            case MSG_HELLO:
            {
                if (m.payload.size() < 3 || get16(m.payload.data()) != PROTOCOL_VERSION)
                {
                    conn.send(MSG_BYE, nullptr, 0);
                    flushOutgoing(500); // let the BYE out before end() closes the socket
                    end("Your partner is running a different version of Devious Bank");
                    return;
                }
                const size_t n = std::min<size_t>(m.payload[2], m.payload.size() - 3);
                partner.assign((const char*)m.payload.data() + 3, n);
                // The partner's newest format follows the name (PK7 if missing or odd).
                partnerMax = PkxFormat::PK7;
                if (m.payload.size() > 3 + n)
                {
                    const uint8_t f = m.payload[3 + n];
                    if (f >= (uint8_t)PkxFormat::PK7 && f <= (uint8_t)PkxFormat::PK9)
                    {
                        partnerMax = (PkxFormat)f;
                    }
                }
                helloReceived = true;
                if (state == Phase::Connecting)
                {
                    state = Phase::Trading;
                }
                break;
            }
            case MSG_OFFER:
            {
                Offer o;
                uint32_t counter = 0;
                std::string why;
                resetConfirmations(); // the pair changed (also unlocks: we can't commit it)
                if (parseOffer(m, o, counter, why))
                {
                    theirs        = std::move(o);
                    theirsCounter = counter;
                    reevaluatePartnerOffer();
                }
                else
                {
                    theirs.reset();
                    theirsOk      = false;
                    theirsProblem = why;
                }
                break;
            }
            case MSG_WITHDRAW:
                resetConfirmations();
                theirs.reset();
                theirsOk = false;
                theirsProblem.clear();
                break;
            case MSG_CONFIRM:
            case MSG_READY:
            {
                if (m.payload.size() != 8 || !mine || !theirs)
                {
                    break;
                }
                // Sender's view: (their offer, my offer). Only counts for the pair we see.
                const bool samePair = get32(&m.payload[0]) == crcTheirs() &&
                                      get32(&m.payload[4]) == crcMine();
                if (!samePair)
                {
                    break; // stale: an offer changed after they sent it
                }
                theyConfirmed = true;
                if (m.type == MSG_READY)
                {
                    partnerReady = true;
                }
                break;
            }
            case MSG_BYE:
            {
                const std::string why =
                    partner.empty() ? "Your partner left the trade" : partner + " left the trade";
                if (state == Phase::Committed)
                {
                    partnerLeft = why; // finish applying this trade first; end afterwards
                }
                else
                {
                    end(why);
                }
                break;
            }
            case MSG_SAVING:
                break; // only the silence limit (above); offers and locks are untouched
            default:
                break; // unknown types (and PING) are ignored
        }
    }

    // ---- offers ----------------------------------------------------------------------------

    void Session::setAcceptCheck(std::function<bool(const Offer&, std::string&)> f)
    {
        acceptCheck = std::move(f);
        reevaluatePartnerOffer();
    }

    void Session::reevaluatePartnerOffer()
    {
        theirsProblem.clear();
        theirsOk = false;
        if (!theirs)
        {
            return;
        }
        if (mine && mine->size() != theirs->size())
        {
            theirsProblem = isBox(*theirs) ? "They offered a whole box: press X to offer yours"
                                           : "They offered one slot: offer one slot too (A)";
            return;
        }
        // Only judged against my offer once I've made one (the accept check looks at where
        // the Pokemon would land, which my offer decides).
        if (mine && acceptCheck && !acceptCheck(*theirs, theirsProblem))
        {
            return;
        }
        theirsOk = true;
    }

    bool Session::offer(const Slot& s, std::string& why)
    {
        if (s.empty() && !s.writable())
        {
            why = "That slot can't receive a Pokemon";
            return false;
        }
        return sendOffer(Offer{s}, why);
    }

    bool Session::offerBox(const Offer& box, std::string& why)
    {
        if (!isBox(box))
        {
            why = "Not a whole box";
            return false;
        }
        if (pokemonCount(box) == 0 && std::none_of(box.begin(), box.end(),
                                          [](const Slot& s) { return s.writable(); }))
        {
            why = "This box can't send or receive anything";
            return false;
        }
        return sendOffer(box, why);
    }

    bool Session::sendOffer(Offer o, std::string& why)
    {
        if (state != Phase::Trading)
        {
            why = "Not connected to a partner";
            return false;
        }
        if (isLocked)
        {
            why = "Locked in: waiting for your partner";
            return false;
        }
        for (size_t i = 0; i < o.size(); i++)
        {
            const Slot& s = o[i];
            // Empty slots receive; a locked empty one (e.g. slots 21-30 of an international
            // Gen 1/2 box) can still be part of a box as long as nothing lands in it, which
            // the accept check makes sure of. Damaged Pokemon never move.
            if (!s.empty() && (!s.movable() || !validLength(s.format, s.length)))
            {
                why = o.size() > 1 ? "Slot " + std::to_string(i + 1) +
                                         " holds a Pokemon that can't be traded (damaged?)"
                                   : "That Pokemon can't be traded";
                return false;
            }
            // Never send the partner a format it can't hold (a PK8/PK9 to a 3DS): it must be
            // converted down first.
            if (s.format > partnerMax)
            {
                why = std::string(o.size() > 1 ? "Slot " + std::to_string(i + 1) + ": " : "") +
                      formatName(s.format) + " must be converted to " + formatName(partnerMax) +
                      " or below for your partner first";
                return false;
            }
        }
        std::vector<uint8_t> p;
        p.push_back((uint8_t)o.size());
        p.push_back(0);
        put32(p, nextCounter + 1);
        for (const Slot& s : o)
        {
            p.push_back((uint8_t)s.format);
            p.push_back(0);
            put16(p, s.length);
            p.insert(p.end(), s.data.begin(), s.data.begin() + s.length);
        }
        if (p.size() > net::MAX_PAYLOAD)
        {
            why = "Offer too large to send";
            return false;
        }
        resetConfirmations();
        mine        = std::move(o);
        mineCounter = ++nextCounter;
        conn.send(MSG_OFFER, p.data(), (uint16_t)p.size());
        reevaluatePartnerOffer(); // my slots changed, so what I can receive may change
        return true;
    }

    void Session::withdraw()
    {
        if (state != Phase::Trading || isLocked || !mine)
        {
            return;
        }
        resetConfirmations();
        mine.reset();
        conn.send(MSG_WITHDRAW, nullptr, 0);
    }

    bool Session::confirm(std::string& why)
    {
        if (state != Phase::Trading)
        {
            why = "Not connected to a partner";
            return false;
        }
        if (!mine || !theirs)
        {
            why = "Both of you need to make an offer first";
            return false;
        }
        if (mine->size() != theirs->size())
        {
            why = "Offer the same kind: one slot each, or a whole box each";
            return false;
        }
        if (pokemonCount(*mine) == 0 && pokemonCount(*theirs) == 0)
        {
            why = "Nothing to trade: at least one of you has to offer a Pokemon";
            return false;
        }
        if (!theirsOk)
        {
            why = theirsProblem.empty() ? "You can't receive that Pokemon here" : theirsProblem;
            return false;
        }
        if (iConfirmed)
        {
            return true;
        }
        iConfirmed = true;
        std::vector<uint8_t> p;
        put32(p, crcMine());
        put32(p, crcTheirs());
        conn.send(MSG_CONFIRM, p.data(), (uint16_t)p.size());
        return true;
    }

    void Session::resetConfirmations()
    {
        iConfirmed    = false;
        theyConfirmed = false;
        partnerReady  = false;
        isLocked      = false;
    }

    uint32_t Session::crcMine() const { return mine ? offerId(*mine, mineCounter) : 0; }
    uint32_t Session::crcTheirs() const { return theirs ? offerId(*theirs, theirsCounter) : 0; }

    // ---- lock and commit -------------------------------------------------------------------

    void Session::tryLock()
    {
        if (isLocked || !iConfirmed || !theyConfirmed || !mine || !theirs || !theirsOk ||
            mine->size() != theirs->size() ||
            (pokemonCount(*mine) == 0 && pokemonCount(*theirs) == 0))
        {
            return;
        }

        // Write every Pokemon that moves to the SD card BEFORE promising anything to the
        // partner: sent.pkN / received.pkN, or sent_NN / received_NN (box slot) for a box.
        std::string dir = std::string(TRADE_LOG_DIR) + "/" + fs::timestamp() + "_" +
                          fs::sanitize(partner.empty() ? "partner" : partner);
        bool ok = fs::mkdirs(dir);
        const bool box = isBox(*mine);
        for (size_t i = 0; ok && i < mine->size(); i++)
        {
            char num[16] = "";
            if (box) std::snprintf(num, sizeof(num), "_%02u", (unsigned)(i + 1));
            const Slot& s = (*mine)[i];
            const Slot& r = (*theirs)[i];
            if (!s.empty())
            {
                ok = fs::writeFileVerified(
                    dir + "/sent" + num + "." + ext(s.format), s.data.data(), s.length);
            }
            if (ok && !r.empty())
            {
                ok = fs::writeFileVerified(
                    dir + "/received" + num + "." + ext(r.format), r.data.data(), r.length) &&
                     // First time here: keep its original bytes for good (db_originals).
                     originals::archive(r, "Traded from " + (partner.empty() ? "partner" : partner));
            }
        }
        if (!ok)
        {
            // Without the safety copy, don't trade. Confirmations are final for a pair, so
            // back out the only safe way: withdraw the offer (a new pair if re-offered).
            withdraw();
            theirsProblem = "Couldn't write the trade log / originals archive to the SD card; offer withdrawn";
            return;
        }
        logPath  = dir;
        isLocked = true;
        std::vector<uint8_t> p;
        put32(p, crcMine());
        put32(p, crcTheirs());
        conn.send(MSG_READY, p.data(), (uint16_t)p.size());
    }

    void Session::tryCommit()
    {
        if (isLocked && partnerReady)
        {
            state = Phase::Committed;
        }
    }

    void Session::completeCommit()
    {
        mine.reset();
        theirs.reset();
        theirsOk = false;
        theirsProblem.clear();
        resetConfirmations();
        if (state == Phase::Committed)
        {
            state = Phase::Trading;
            if (!partnerLeft.empty())
            {
                end(partnerLeft);
            }
            else if (conn.failed())
            {
                end(conn.error().empty() ? "Connection lost" : conn.error());
            }
        }
    }
}
