/* Native EwokOS entry point for `/bin/nsh`.
 *
 * Sets up the unified per-thread `TPIDR_EL0` block (preserving EwokOS's
 * 24-byte `emutls_block_t` at offset 0 and instantiating Rust's ELF `.tdata`
 * / `.tbss` starting at offset 64) before transferring control to the Rust
 * runtime entry `nsh_ewokos_main(argc, argv)`.
 */
#include <stdint.h>
#include <stdio.h>

extern void ewok_tls_init_current_thread(void);
extern int32_t nsh_ewokos_main(int32_t argc, const char* const* argv);

int main(int argc, char** argv) {
    ewok_tls_init_current_thread();
    return (int)nsh_ewokos_main((int32_t)argc, (const char* const*)argv);
}
