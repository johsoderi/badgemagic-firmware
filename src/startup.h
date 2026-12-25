#ifndef __STARTUP_H__
#define __STARTUP_H__

#include <stdint.h>

/* the setting's value for "on": the web app and badgetool send it too */
#define STARTUP_ON	50

int startup_frame(uint32_t ms);

#endif /* __STARTUP_H__ */
