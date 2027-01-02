#include "user/sdk/exo_user.h"

static void app_main(void) {
    sys_print("\n[hello.elf (Ring 3)] Hello from a standalone ELF binary loaded via ExoFS!\n");
    sys_print("[hello.elf (Ring 3)] Running in an address space of its own with randomized stack canary.\n\n");
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    app_main();
    sys_exit(0);
}
