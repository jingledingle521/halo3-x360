// Settings for the Xbox 360 build (x360_config.cpp): the value of a name upstream reads from the environment, from
// game:\halo3_x360.ini or its default, or 0 when it has neither.
#ifndef X360_CONFIG_H
#define X360_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

const char *x360_config(const char *name);

#ifdef __cplusplus
}
#endif

#endif
