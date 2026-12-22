/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the SLiRP port forwarding rules of a network adapter,
 *          like the Qt SlirpForwardingDialog (qt_slirpforwardingdialog.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_SLIRPFORWARDING_HPP
#define HAIKU_SLIRPFORWARDING_HPP

#include <vector>

class BWindow;

struct SlirpRule {
    int protocol; /* 0 TCP, 1 UDP */
    int external;
    int internal;

    bool operator==(const SlirpRule &o) const
    {
        return (protocol == o.protocol) && (external == o.external) && (internal == o.internal);
    }
};

/* The rules an adapter has in the configuration. The PC Card sockets follow
   the NET_CARD_MAX adapters in the numbering. */
std::vector<SlirpRule> haiku_slirp_rules_read(int nic_index);
/* Written from a page's Save() only, so Cancel drops the changes. */
void haiku_slirp_rules_write(int nic_index, const std::vector<SlirpRule> &rules);
/* Edits rules; true when the user pressed OK. */
bool haiku_slirp_rules_edit(BWindow *parent, int nic_index, std::vector<SlirpRule> &rules);

#endif
