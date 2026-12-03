/*
 * vessel_bridge.cpp -- C interface to the Vessel engine; see vessel_bridge.h.
 *
 * Mirrors how the Vessel Rack module drives the engine: a DualBowlAdapter
 * at Balanced quality, high-energy damping refreshed at 1 kHz, felt
 * strikes given twice the energy, and sleep once the bowl has been idle
 * and nearly silent for a tenth of a second.
 */
#include <new>
#include "vessel/DualBowlAdapter.hpp"
#include "vessel/SeedProfiles.hpp"
#include "vessel_bridge.h"

namespace {
/* the module's output gain is 8 V per unit of pickup velocity, with 5 V as
   a full-scale signal: 8/5 makes a firm strike come out near -1..1 */
constexpr double OUTPUT_SCALE = 8.0 / 5.0;
constexpr double SLEEP_ENERGY = 2e-14;
}

struct vbowl {
    vessel::DualBowlAdapter audio;
    vessel::EngineSettings settings;
    double rate = 44100, beat = 0;
    int bowl = VBOWL_METAL, mallet = VMALLET_WOOD;
    bool configured = false, needs_configure = true, sleeping = true;
    bool strike_pending = false, rotate = false;
    double velocity = 0, speed = 0.4, pressure = 2.5;
    double idle = 0;
    unsigned control = 0;           /* samples to the next 1 kHz update */
};

static bool
configure(vbowl *b)
{
    const auto &bowl = vessel::seedBowls[b->bowl % vessel::seedBowlCount];
    const auto &mallet = vessel::seedMallets[b->mallet % vessel::seedMalletCount];

    b->configured = b->audio.configure(bowl, mallet, b->settings, b->beat, b->rate,
                                       vessel::ProcessingQuality::Balanced);
    b->needs_configure = false;
    return b->configured;
}

extern "C" vbowl *
vbowl_new(double rate)
{
    vbowl *b = new (std::nothrow) vbowl;

    if (b != nullptr)
        b->rate = rate;
    return b;
}

extern "C" void
vbowl_free(vbowl *b)
{
    delete b;
}

extern "C" int
vbowl_tune(vbowl *b, int bowl, int mallet, double freq_hz, double beat_hz, double decay_mult)
{
    if (b == nullptr || freq_hz < 20 || freq_hz > 2000)
        return 0;
    b->bowl = bowl;
    b->mallet = mallet;
    b->settings.frequency = freq_hz;
    b->settings.decayMultiplier = decay_mult > 0 ? decay_mult : 1.0;
    b->beat = beat_hz < 0 ? 0 : beat_hz > 33 ? 33 : beat_hz;
    b->needs_configure = true;
    if (!b->sleeping)               /* sounding: retune now */
        return configure(b) ? 1 : 0;
    return 1;
}

extern "C" void
vbowl_strike(vbowl *b, double velocity)
{
    if (b == nullptr || velocity <= 0)
        return;
    b->strike_pending = true;
    b->velocity = velocity > 1 ? 1 : velocity;
}

extern "C" void
vbowl_rub(vbowl *b, int on, double speed, double pressure)
{
    if (b == nullptr)
        return;
    b->rotate = on != 0;
    b->speed = speed;
    b->pressure = pressure;
}

extern "C" void
vbowl_render(vbowl *b, float *out, int frames, float gain)
{
    if (b == nullptr)
        return;
    const double scale = OUTPUT_SCALE * gain;
    const unsigned per_ms = (unsigned)(b->rate / 1000 + 0.5);

    for (int i = 0; i < frames; ++i) {
        vessel::HostControls c;
        c.strikeEvent = b->strike_pending;
        c.velocity = b->velocity;
        c.strikeVelocityScale = b->mallet == VMALLET_FELT ? 2.0 : 1.0;
        c.rotate = b->rotate;
        c.speed = b->speed;
        c.pressure = b->pressure;
        b->strike_pending = false;
        if (c.rotate || c.strikeEvent) {        /* wake */
            b->sleeping = false;
            b->idle = 0;
        }
        if (b->sleeping)
            return;                             /* asleep: costs nothing */
        if (!b->configured || b->needs_configure)
            if (!configure(b)) {
                b->sleeping = true;
                return;
            }
        if (b->control == 0) {
            b->audio.updateHighEnergyDamping();
            b->control = per_ms;
        }
        b->control--;
        const vessel::DualBowlFrame f = b->audio.process(c);
        if (f.fault) {
            vbowl_silence(b);
            return;
        }
        out[i * 2]     += (float)(f.audio.left * scale);
        out[i * 2 + 1] += (float)(f.audio.right * scale);
        if (!c.rotate && !b->audio.engine().strikerActive()
            && !b->audio.rightEngine().strikerActive()
            && b->audio.engine().contactEngagement() == 0
            && b->audio.rightEngine().contactEngagement() == 0
            && f.leftEnergy < SLEEP_ENERGY && f.rightEnergy < SLEEP_ENERGY) {
            b->idle += 1.0 / b->rate;
            if (b->idle >= 0.1)
                b->sleeping = true;
        } else
            b->idle = 0;
    }
}

extern "C" int
vbowl_awake(const vbowl *b)
{
    return b != nullptr && (!b->sleeping || b->strike_pending || b->rotate);
}

extern "C" void
vbowl_silence(vbowl *b)
{
    if (b == nullptr)
        return;
    b->audio.reset();
    b->rotate = false;
    b->strike_pending = false;
    b->sleeping = true;
    b->idle = 0;
}
