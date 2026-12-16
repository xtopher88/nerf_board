// The sensors stream (sense.stream): the buttons, the battery, USB power and the charger, sent as a "sense" event
// whenever one of them changes. The phone page's Sensors tab shows them; the motion sensor has its own stream
// (imu.stream).
//
//   {"ev": "sense", "t": ms, "trigger": bool, "side": bool, "mv": n, "pct": n, "usb": bool, "charge": "no_usb"}
//
// side is the button on the MODE connector. charge is power::to_string(): no_usb, charging, charged or fault.
// Plain C++17: the change rules are host-tested.
#pragma once

#include <cstdint>
#include <string>

#include "link/server.h"

namespace nerf_link {

struct SenseState {
    bool trigger = false;
    bool side = false;
    bool usb = false;
    int mv = 0;  // battery, 0 before the first reading
    std::string charge = "no_usb";
};

// A rough battery percentage from the cell voltage: a straight line from 3.3 V (0 %) to 4.15 V (100 %). The same
// figure as the Bluetooth Battery Service.
int battery_percent(int mv);

// Decides when to send. A button, USB or the charger changing sends at once. The battery alone sends when it has moved
// by kBatteryStepMv since the last send, at most once every kBatteryEveryMs (the reading wanders under load).
class SenseTracker {
public:
    static constexpr int kBatteryStepMv = 10;
    static constexpr int64_t kBatteryEveryMs = 1000;

    // True if s should be sent now; it then becomes the last state sent.
    bool update(const SenseState& s, int64_t now_ms);
    // The next update sends, whatever changed.
    void reset() { sent_ = false; }

private:
    bool sent_ = false;
    SenseState last_;
    int64_t last_mv_ms_ = 0;
};

// The event's members after "ev", also used for sense.stream's reply: t, trigger, side, mv, pct, usb, charge.
void write_sense(Reply& r, const SenseState& s, int64_t t_ms);

}  // namespace nerf_link
