/*
 * vessel_bridge.h -- C interface to the Vessel singing-bowl engine
 * (sound/vessel, C++).  A bowl is struck by a mallet or rubbed around its
 * rim so it sings; with a beat frequency it is two bowls a few Hz apart,
 * slowly beating against each other.
 *
 * vbowl_new/vbowl_free allocate, so call them outside the audio thread.
 * Everything else is allocation-free and meant for the audio thread
 * (under snd_backend_lock).  A bowl that has rung out sleeps and costs
 * nothing until it is struck or rubbed again.
 */
#ifndef ROGUE_VESSEL_BRIDGE_H
#define ROGUE_VESSEL_BRIDGE_H

#ifdef __cplusplus
extern "C" {
#endif

enum { VBOWL_METAL, VBOWL_CRYSTAL };
enum { VMALLET_WOOD, VMALLET_SUEDE, VMALLET_SILICONE, VMALLET_FELT };

typedef struct vbowl vbowl;

vbowl *vbowl_new(double rate);
void   vbowl_free(vbowl *b);

/*
 * Tune: which bowl and mallet, the fundamental in Hz, the beating
 * between two bowls in Hz (0 = one bowl), and a decay multiplier (1 =
 * the bowl's own ring; smaller dies sooner).  Takes effect at once if
 * the bowl is sounding (the pitch moves with the ringing), otherwise at
 * its next strike or rub.  Returns 0 if the tuning is out of range.
 */
int    vbowl_tune(vbowl *b, int bowl, int mallet, double freq_hz, double beat_hz,
                  double decay_mult);
/* strike with the mallet, velocity 0..1 */
void   vbowl_strike(vbowl *b, double velocity);
/* rub the rim (on = 1) or lift off (0); speed in revolutions/s ~0.2..1,
   pressure ~1..4 */
void   vbowl_rub(vbowl *b, int on, double speed, double pressure);
/* add `frames` stereo frames (about -1..1) times gain into out */
void   vbowl_render(vbowl *b, float *out, int frames, float gain);
/* 1 while sounding or being played; 0 once asleep */
int    vbowl_awake(const vbowl *b);
/* stop at once and go to sleep */
void   vbowl_silence(vbowl *b);

#ifdef __cplusplus
}
#endif

#endif
