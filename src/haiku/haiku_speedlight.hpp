/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the speed light of the Settings window
 *          (qt_speedlight.cpp).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_SPEEDLIGHT_HPP
#define HAIKU_SPEEDLIGHT_HPP

#include <View.h>

#include <string>

extern "C" {
#include <beige/hostspeed.h>
}

class BButton;
class BStringView;
class LightView;

/* The machine as the Settings pages have it, not yet saved. */
struct speed_machine_t {
    hostspeed_query_t query = {};
    std::string       video_names[HOSTSPEED_VIDEO_MAX];
    bool              softfloat = false;
};

/* Filled in by the Machine and the Display page. */
void settings_machine_speed_query(speed_machine_t &m);
void settings_display_speed_query(int machine_id, speed_machine_t &m);

/* The light at the foot of the Settings window: whether that machine is
   likely to keep 100% on this computer. The computer's speed is measured
   once, by a second Beige process, and kept in host-speed.ini in the global
   configuration folder, which the Qt UI reads and writes too. */
class SpeedLight : public BView {
public:
    SpeedLight();
    ~SpeedLight() override;

    void AttachedToWindow() override;
    void MessageReceived(BMessage *message) override;

    void SetMachine(const speed_machine_t &m);

private:
    void Refresh();

    speed_machine_t machine;
    LightView      *light;
    BStringView    *text;
    BButton        *again;
};

#endif
