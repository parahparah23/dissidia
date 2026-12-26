// psp_upnp.h: ask the home router to forward the ad-hoc UDP port (UPnP IGD), for direct internet play without the party server.
//
// LAN mode with Direct Peers needs the other player to reach this machine's UDP port. With UPnP on (Network page, or
// PSPRECOMP_ADHOC_UPNP=1) a worker thread asks the router to forward it (one-hour lease renewed every 30 minutes) and
// reads the public address. The mapping is removed when UPnP is turned off or the game quits.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

void psp_upnp_set_enabled(bool on);   // saved by the settings menu; on: map the port (now, or once the ad-hoc socket exists)
bool psp_upnp_enabled();
void psp_upnp_port(uint16_t port);    // the ad-hoc layer's bound UDP port (0: none yet)
std::string psp_upnp_status();        // one line for the Network page ("Off", "Looking for the router...", "Open: 1.2.3.4:27312", ...)
std::string psp_upnp_public_address();  // "1.2.3.4:27312" while the port is open, else ""
void psp_upnp_shutdown();             // quit: the worker removes the mapping; waits for it, 1 s at most

// PPSSPP-compatible mode (psp_adhoc_pro.cpp): every PDP (UDP) and PTP (TCP) port the game opened is forwarded as
// PPSSPP's UPnP_Add does: the external port is the original port when "UPnP use original port" is on (internal = port +
// offset). An empty list removes the forwards. Replaces psp_upnp_port's single UDP port.
struct PspUpnpPort {
    bool tcp = false;
    uint16_t external_port = 0, internal_port = 0;
    bool operator==(const PspUpnpPort& o) const { return tcp == o.tcp && external_port == o.external_port && internal_port == o.internal_port; }
    bool operator!=(const PspUpnpPort& o) const { return !(*this == o); }
};
void psp_upnp_set_ports(const std::vector<PspUpnpPort>& ports);
