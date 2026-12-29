// MPCtakt MIDI out (0.36): a virtual ALSA sequencer port named "MPCtakt", opened at run time.
//
// WHY: the MPC discards the MIDI that a plugin returns to the host (SDK docs, host-contract). A plugin runs inside the
// MPC's own Linux process, so it can open its own ALSA sequencer client and publish an output port; whether the MPC
// lists that port as a MIDI input is what the hardware test tells. libasound is loaded with dlopen: when it is missing
// (or /dev/snd/seq cannot be opened) the plugin keeps working and only reports the state.
//
// Worker thread only (system calls). No ALSA header is needed: the few structures used are fixed by the ALSA ABI.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#if !defined(_WIN32)
  #include <dlfcn.h>
#endif

namespace tk {

class AlsaMidiOut
{
public:
    ~AlsaMidiOut() { close(); }
    bool isOpen() const { return seq_ != nullptr; }
    const std::string& state() const { return state_; }

    bool open(const char* clientName, const char* portName, bool duplex = false)
    {
#if defined(_WIN32)
        (void)clientName; (void)portName; state_ = "not available on this system"; return false;
#else
        if (seq_) return true;
        if (!lib_)
        {
            lib_ = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
            if (!lib_) { state_ = "no libasound on this system"; return false; }
            seqOpen_    = (FnOpen)dlsym(lib_, "snd_seq_open");
            seqClose_   = (FnClose)dlsym(lib_, "snd_seq_close");
            setName_    = (FnSetName)dlsym(lib_, "snd_seq_set_client_name");
            createPort_ = (FnCreatePort)dlsym(lib_, "snd_seq_create_simple_port");
            output_     = (FnOutput)dlsym(lib_, "snd_seq_event_output_direct");
            clientId_   = (FnClientId)dlsym(lib_, "snd_seq_client_id");
            if (!seqOpen_ || !seqClose_ || !setName_ || !createPort_ || !output_ || !clientId_) { state_ = "libasound without the sequencer"; return false; }
        }
        void* h = nullptr;
        const int r = seqOpen_(&h, "default", duplex ? kOpenDuplex : kOpenOutput, kNonBlock);
        if (r < 0 || !h) { state_ = "cannot open the ALSA sequencer (" + std::to_string(r) + ")"; return false; }
        setName_(h, clientName);
        const int p = createPort_(h, portName, kCapRead | kCapSubsRead, kTypeMidiGeneric | kTypeSoftware | kTypeApplication);
        if (p < 0) { seqClose_(h); state_ = "cannot create the port (" + std::to_string(p) + ")"; return false; }
        seq_ = h; port_ = p;
        state_ = "port " + std::to_string(clientId_(h)) + ":" + std::to_string(p) + " \"" + portName + "\" open";
        sent_ = 0;
        return true;
#endif
    }
    void close()
    {
#if !defined(_WIN32)
        if (seq_ && seqClose_) seqClose_(seq_);
#endif
        seq_ = nullptr;
    }
    // a Control Change on channel 0..15
    bool cc(int channel, int controller, int value)
    {
        if (!seq_) return false;
        Event e; std::memset(&e, 0, sizeof e);
        e.type = kEvController; e.queue = kQueueDirect;
        e.source.port = (uint8_t)port_;
        e.dest.client = kAddrSubscribers; e.dest.port = kAddrUnknown;
        e.data.control.channel = (uint8_t)(channel & 15);
        e.data.control.param = (uint32_t)(controller & 127);
        e.data.control.value = value < 0 ? 0 : value > 127 ? 127 : value;
        const int r = output_(seq_, &e);
        if (r >= 0) ++sent_;
        return r >= 0;
    }
    // 0.42: a note on (velocity > 0) or note off (velocity 0) on channel 0..15
    bool note(int channel, int key, int velocity)
    {
        if (!seq_) return false;
        Event e; std::memset(&e, 0, sizeof e);
        e.type = velocity > 0 ? kEvNoteOn : kEvNoteOff; e.queue = kQueueDirect;
        e.source.port = (uint8_t)port_;
        e.dest.client = kAddrSubscribers; e.dest.port = kAddrUnknown;
        e.data.raw[0] = (uint8_t)(channel & 15); e.data.raw[1] = (uint8_t)(key & 127);
        e.data.raw[2] = (uint8_t)(velocity < 0 ? 0 : velocity > 127 ? 127 : velocity);
        const int r = output_(seq_, &e);
        if (r >= 0) ++notes_;
        return r >= 0;
    }
    // 0.51: a System Exclusive message, F0 ... F7 included (variable-length event: ALSA copies the bytes)
    bool sysex(const uint8_t* bytes, size_t len)
    {
        if (!seq_ || len < 2 || bytes[0] != 0xF0 || bytes[len - 1] != 0xF7) return false;
        Event e; std::memset(&e, 0, sizeof e);
        e.type = kEvSysex; e.flags = kLengthVariable; e.queue = kQueueDirect;
        e.source.port = (uint8_t)port_;
        e.dest.client = kAddrSubscribers; e.dest.port = kAddrUnknown;
        const uint32_t n = (uint32_t)len; const void* ptr = bytes;   // snd_seq_ev_ext_t: { unsigned len; void* ptr; } packed
        std::memcpy(e.data.raw, &n, 4); std::memcpy(e.data.raw + 4, &ptr, sizeof ptr);
        const int r = output_(seq_, &e);
        if (r >= 0) ++sysex_;
        return r >= 0;
    }
    unsigned sysexSent() const { return sysex_; }
    // 0.51: connects our port to the first port of another client whose name contains `probe` and that takes
    // subscriptions (the OXI ONE: "OXI ONE MPC MIDI 1"; the MPC's own mirror of it takes none). Already connected
    // counts. Returns "client:port", or "" when there is none (unplugged). Cheap: a few clients, every 2 s at most.
    std::string connectByName(const char* probe)
    {
#if defined(_WIN32)
        (void)probe; return "";
#else
        if (!seq_ || !lib_ || !probe || !*probe) return "";
        if (!qReady_)
        {
            qReady_ = true;
            auto sym = [&](const char* n) { return dlsym(lib_, n); };
            ciMalloc_ = (int (*)(void**))sym("snd_seq_client_info_malloc"); ciFree_ = (void (*)(void*))sym("snd_seq_client_info_free");
            ciSet_ = (void (*)(void*, int))sym("snd_seq_client_info_set_client"); nextClient_ = (int (*)(void*, void*))sym("snd_seq_query_next_client");
            ciGet_ = (int (*)(void*))sym("snd_seq_client_info_get_client");
            piMalloc_ = (int (*)(void**))sym("snd_seq_port_info_malloc"); piFree_ = (void (*)(void*))sym("snd_seq_port_info_free");
            piSetC_ = (void (*)(void*, int))sym("snd_seq_port_info_set_client"); piSetP_ = (void (*)(void*, int))sym("snd_seq_port_info_set_port");
            nextPort_ = (int (*)(void*, void*))sym("snd_seq_query_next_port"); piPort_ = (int (*)(void*))sym("snd_seq_port_info_get_port");
            piName_ = (const char* (*)(void*))sym("snd_seq_port_info_get_name"); piCap_ = (unsigned (*)(void*))sym("snd_seq_port_info_get_capability");
            connectTo_ = (int (*)(void*, int, int, int))sym("snd_seq_connect_to");
        }
        if (!ciMalloc_ || !ciFree_ || !ciSet_ || !nextClient_ || !ciGet_ || !piMalloc_ || !piFree_ || !piSetC_ || !piSetP_
            || !nextPort_ || !piPort_ || !piName_ || !piCap_ || !connectTo_) return "";
        const int mine = clientId_(seq_);
        std::string found;
        void* ci = nullptr; void* pi = nullptr;
        if (ciMalloc_(&ci) < 0 || piMalloc_(&pi) < 0) { if (ci) ciFree_(ci); if (pi) piFree_(pi); return ""; }
        ciSet_(ci, -1);
        while (found.empty() && nextClient_(seq_, ci) >= 0)
        {
            const int c = ciGet_(ci);
            if (c == mine) continue;
            piSetC_(pi, c); piSetP_(pi, -1);
            while (found.empty() && nextPort_(seq_, pi) >= 0)
            {
                const unsigned cap = piCap_(pi);
                const char* nm = piName_(pi);
                if (!(cap & kCapWrite) || !(cap & kCapSubsWrite) || !nm || !std::strstr(nm, probe)) continue;
                const int pt = piPort_(pi);
                const int r = connectTo_(seq_, port_, c, pt);
                if (r >= 0 || r == -16 /* EBUSY: connected already */) found = std::to_string(c) + ":" + std::to_string(pt);
            }
        }
        ciFree_(ci); piFree_(pi);
        return found;
#endif
    }
    // 0.50.1: a report of the ALSA sequencer seen from inside the MPC: every client and port (name, capabilities),
    // and for the ports whose name contains `probe` a connection test from a port of ours (made, then undone at once:
    // nothing is sent). Tells whether a second program may write to a device that the MPC uses (the OXI ONE).
    std::string survey(const char* probe)
    {
#if defined(_WIN32)
        (void)probe; return "not available on this system\n";
#else
        void* lib = lib_ ? lib_ : dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return "no libasound on this system\n";
        if (!lib_) lib_ = lib;
        auto sym = [&](const char* n) { return dlsym(lib, n); };
        auto open = (FnOpen)sym("snd_seq_open"); auto close = (FnClose)sym("snd_seq_close");
        auto setName = (FnSetName)sym("snd_seq_set_client_name"); auto createPort = (FnCreatePort)sym("snd_seq_create_simple_port");
        auto myId = (FnClientId)sym("snd_seq_client_id");
        auto ciMalloc = (int (*)(void**))sym("snd_seq_client_info_malloc"); auto ciFree = (void (*)(void*))sym("snd_seq_client_info_free");
        auto ciSet = (void (*)(void*, int))sym("snd_seq_client_info_set_client"); auto nextClient = (int (*)(void*, void*))sym("snd_seq_query_next_client");
        auto ciGet = (int (*)(void*))sym("snd_seq_client_info_get_client"); auto ciName = (const char* (*)(void*))sym("snd_seq_client_info_get_name");
        auto piMalloc = (int (*)(void**))sym("snd_seq_port_info_malloc"); auto piFree = (void (*)(void*))sym("snd_seq_port_info_free");
        auto piSetC = (void (*)(void*, int))sym("snd_seq_port_info_set_client"); auto piSetP = (void (*)(void*, int))sym("snd_seq_port_info_set_port");
        auto nextPort = (int (*)(void*, void*))sym("snd_seq_query_next_port"); auto piPort = (int (*)(void*))sym("snd_seq_port_info_get_port");
        auto piName = (const char* (*)(void*))sym("snd_seq_port_info_get_name"); auto piCap = (unsigned (*)(void*))sym("snd_seq_port_info_get_capability");
        auto connectTo = (int (*)(void*, int, int, int))sym("snd_seq_connect_to"); auto disconnectTo = (int (*)(void*, int, int, int))sym("snd_seq_disconnect_to");
        if (!open || !close || !setName || !createPort || !myId || !ciMalloc || !ciFree || !ciSet || !nextClient || !ciGet || !ciName
            || !piMalloc || !piFree || !piSetC || !piSetP || !nextPort || !piPort || !piName || !piCap || !connectTo || !disconnectTo)
            return "libasound without the sequencer functions\n";
        void* h = nullptr;
        int r = open(&h, "default", 3 /* duplex */, kNonBlock);
        if (r < 0 || !h) return "cannot open the ALSA sequencer (" + std::to_string(r) + ")\n";
        setName(h, "MPCtakt survey");
        const int mine = createPort(h, "survey", kCapRead | kCapSubsRead, kTypeMidiGeneric | kTypeApplication);
        std::string out = "ALSA sequencer, seen by MPCtakt (client " + std::to_string(myId(h)) + ")\n";
        void* ci = nullptr; void* pi = nullptr; ciMalloc(&ci); piMalloc(&pi);
        ciSet(ci, -1);
        while (nextClient(h, ci) >= 0)
        {
            const int c = ciGet(ci);
            out += "client " + std::to_string(c) + " \"" + ciName(ci) + "\"\n";
            piSetC(pi, c); piSetP(pi, -1);
            while (nextPort(h, pi) >= 0)
            {
                const int pt = piPort(pi); const unsigned cap = piCap(pi);
                const std::string nm = piName(pi);
                char b[64]; std::snprintf(b, sizeof b, "  port %d caps 0x%x%s%s", pt, cap, (cap & 2u) ? " write" : "", (cap & 64u) ? " subs-write" : "");
                out += b + std::string(" \"") + nm + "\"";
                if (probe && *probe && nm.find(probe) != std::string::npos && mine >= 0)
                {
                    const int cr = connectTo(h, mine, c, pt);
                    out += cr >= 0 ? "  -> connection test: OK" : "  -> connection test: refused (" + std::to_string(cr) + ")";
                    if (cr >= 0) disconnectTo(h, mine, c, pt);
                }
                out += "\n";
            }
        }
        ciFree(ci); piFree(pi); close(h);
        return out;
#endif
    }
    unsigned notes() const { return notes_; }
    unsigned sent() const { return sent_; }

private:
    // ALSA ABI (alsa/seq_event.h, alsa/seq.h)
    struct Addr { uint8_t client, port; };
    struct Ctrl { uint8_t channel, unused1, unused2, unused3; uint32_t param; int32_t value; };
    struct Event
    {
        uint8_t type, flags, tag, queue;
        uint32_t time[2];              // snd_seq_timestamp_t (8 bytes)
        Addr source, dest;
        union { Ctrl control; uint8_t raw[12]; } data;
    };
    static_assert(sizeof(Event) == 28, "snd_seq_event_t is 28 bytes");
    static constexpr int kOpenOutput = 1, kOpenDuplex = 3, kNonBlock = 1;
    static constexpr unsigned kCapWrite = 1u << 1, kCapSubsWrite = 1u << 6;
    static constexpr uint8_t kEvSysex = 130, kLengthVariable = 1u << 2;
    static constexpr unsigned kCapRead = 1u << 0, kCapSubsRead = 1u << 5;
    static constexpr unsigned kTypeMidiGeneric = 1u << 1, kTypeSoftware = 1u << 17, kTypeApplication = 1u << 20;
    static constexpr uint8_t kEvNoteOn = 6, kEvNoteOff = 7, kEvController = 10, kQueueDirect = 253, kAddrSubscribers = 254, kAddrUnknown = 253;

    using FnOpen = int (*)(void**, const char*, int, int);
    using FnClose = int (*)(void*);
    using FnSetName = int (*)(void*, const char*);
    using FnCreatePort = int (*)(void*, const char*, unsigned, unsigned);
    using FnOutput = int (*)(void*, Event*);
    using FnClientId = int (*)(void*);
    void* lib_ = nullptr; void* seq_ = nullptr; int port_ = 0; unsigned sent_ = 0, notes_ = 0, sysex_ = 0;
    bool qReady_ = false;   // 0.51: the query functions of connectByName
    int (*ciMalloc_)(void**) = nullptr; void (*ciFree_)(void*) = nullptr; void (*ciSet_)(void*, int) = nullptr;
    int (*nextClient_)(void*, void*) = nullptr; int (*ciGet_)(void*) = nullptr;
    int (*piMalloc_)(void**) = nullptr; void (*piFree_)(void*) = nullptr; void (*piSetC_)(void*, int) = nullptr; void (*piSetP_)(void*, int) = nullptr;
    int (*nextPort_)(void*, void*) = nullptr; int (*piPort_)(void*) = nullptr; const char* (*piName_)(void*) = nullptr;
    unsigned (*piCap_)(void*) = nullptr; int (*connectTo_)(void*, int, int, int) = nullptr;
    FnOpen seqOpen_ = nullptr; FnClose seqClose_ = nullptr; FnSetName setName_ = nullptr;
    FnCreatePort createPort_ = nullptr; FnOutput output_ = nullptr; FnClientId clientId_ = nullptr;
    std::string state_ = "off";
};

} // namespace tk
