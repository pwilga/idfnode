#include "supervisor.h"

#ifdef HAS_DEVICE_HANDLERS
extern void device_handlers_init(void);
#endif

// The adapters in the build are registered already, see SUPERVISOR_ADAPTER_REGISTER
void app_main(void) {
    supervisor_init();

#ifdef HAS_DEVICE_HANDLERS
    // Call device-specific initialization
    device_handlers_init();
#endif
}
