// Forwards to upstream's port/sdk/include/port_start_menu_settings.h. That folder can't go on the include path: its own math.h, string.h
// and stddef.h would shadow the XDK's. Included by its path so its own relative includes (../runtime/...) resolve.
#include "../upstream/port/sdk/include/port_start_menu_settings.h"
