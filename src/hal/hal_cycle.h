#ifndef HAL_CYCLE_H
#define HAL_CYCLE_H
#include "hpm_csr_regs.h"
#include "riscv/riscv_core.h"

#define _hal_get_cycle_l32()  (read_csr(CSR_CYCLE))
#define _hal_get_cycle_h32()  (read_csr(CSR_CYCLEH))

#define _hal_get_mcycle_l32()  (read_csr(CSR_MCYCLE))
#define _hal_get_mcycle_h32()  (read_csr(CSR_MCYCLEH))



#endif  /* HAL_CYCLE_H */








