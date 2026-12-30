#ifndef CPU_PROFILE_H
#define CPU_PROFILE_H

#ifdef __cplusplus
extern "C" {
#endif

/* BEIGE_PROFILE=<file>: sample the calling thread (the emulation thread)
   until cpu_profile_stop() or exit (cpu_profile.c). */
extern void cpu_profile_start(void);
extern void cpu_profile_start_ap(void);
extern void cpu_profile_stop(void);
extern void cpu_profile_reset(void); /* debug_cmd "profile reset" */
extern void cpu_profile_write_now(void); /* debug_cmd "profile write" */

#ifdef __cplusplus
}
#endif

#endif
