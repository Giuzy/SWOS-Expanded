#ifndef TEST_DRIVER_H
#define TEST_DRIVER_H

/* Universal diagnostic test driver (all countries, all competitions).
 * Active only when SWOS_TEST_DRIVER names a scenario file; otherwise every
 * function is a no-op and the normal game path is untouched.
 *
 * Scenario file (one instruction per line, '#' starts a comment):
 *   wait <ms>        delay before the next instruction
 *   key <name>       press and release a key through SDL_PushEvent (normal input path)
 *   shot <name>      real rendered screenshot (SDL_RenderReadPixels) to SWOS_TEST_SHOT_DIR
 *   quit             request the normal SDL quit path
 *
 * Optional environment:
 *   SWOS_TEST_SAVE_DIR  isolated save directory (swos_set_save_dir)
 *   SWOS_TEST_SHOT_DIR  screenshot directory (default: current directory)
 */
void TestDriver_Init(void);
void TestDriver_Pump(void);
int TestDriver_Active(void);

/* Implemented in platform_sdl.c: capture the presented frame under the render mutex. */
int Platform_TestScreenshot(const char *name);

#endif
