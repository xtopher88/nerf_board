// The sensors stream's change rules and members. See include/link/sense.h.
#include "link/sense.h"

#include <cstdlib>

namespace nerf_link {

int battery_percent(int mv) {
    if (mv <= 3300) return 0;
    if (mv >= 4150) return 100;
    return (mv - 3300) * 100 / (4150 - 3300);
}

bool SenseTracker::update(const SenseState& s, int64_t now_ms) {
    bool send = !sent_ || s.trigger != last_.trigger || s.side != last_.side || s.usb != last_.usb ||
                s.charge != last_.charge;
    if (!send && std::abs(s.mv - last_.mv) >= kBatteryStepMv && now_ms - last_mv_ms_ >= kBatteryEveryMs) send = true;
    if (!send) return false;
    last_mv_ms_ = now_ms;
    sent_ = true;
    last_ = s;
    return true;
}

void write_sense(Reply& r, const SenseState& s, int64_t t_ms) {
    r.key("t").integer(t_ms);
    r.key("trigger").boolean(s.trigger);
    r.key("side").boolean(s.side);
    r.key("mv").integer(s.mv);
    r.key("pct").integer(battery_percent(s.mv));
    r.key("usb").boolean(s.usb);
    r.key("charge").str(s.charge);
}

}  // namespace nerf_link
