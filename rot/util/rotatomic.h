/**
 * @Brief:  统一原子操作接口。
 *
 *          全工程只通过这里的宏访问共享的原子变量，不直接写 __atomic 内建、
 *          也不用关中断或临界区。底层是 GCC __atomic：
 *          RV32 上编译成 amoswap / amoadd 这类单条原子指令，不阻塞中断。
 *
 *          以后换编译器、换平台、或者要给某些操作加强内存序，
 *          只改本文件即可，业务代码不用动。
 *
 *          约定：被原子访问的变量声明为 volatile，并且只通过本文件的宏读写。
 */
#ifndef ROT_ATOMIC_H
#define ROT_ATOMIC_H

#include <stdbool.h>
#include <stdint.h>

#ifndef ROTATOMIC_USE
#define ROTATOMIC_USE 1
#endif

#if ROTATOMIC_USE

/*
 * 内存序说明（单核 MCU，没有缓存一致性问题的前提下）：
 * - 计数器（只要求不丢更新）用 RELAXED，不产生额外 fence，开销最小；
 * - 占用标志用 ACQUIRE/RELEASE，保证"拿到标志之后读到的数据"和
 *   "释放标志之前写的数据"不会被编译器跨越重排。
 */

/**
 * @brief:  Read and write the values of atomic variables.
 * @param:  var: the atomic variable
 * @param:  dat: value to write
 * @return: The value of the atomic variable after the operation.
 */
#define rotaomc_read(var)           __atomic_load_n(&(var), __ATOMIC_ACQUIRE)
#define rotaomc_write(var, dat)     __atomic_store_n(&(var), (dat), __ATOMIC_RELEASE)

/*
 * 顺序一致读写：用于 seqlock 这类要求“第一次读 → 数据访问 → 第二次读”
 * 不被编译器/CPU 重排的场景。普通队列的 head/tail 用上面的 ACQUIRE/RELEASE
 * 就够了，不要滥用 SEQ_CST，它会多出 fence。
 */
#define rotaomc_read_seqcst(var)        __atomic_load_n(&(var), __ATOMIC_SEQ_CST)
#define rotaomc_write_seqcst(var, dat)  __atomic_store_n(&(var), (dat), __ATOMIC_SEQ_CST)

/* 计数器读取：不需要内存序，用在中断/热路径上 */
/**
 * @brief:  Read the value of an atomic variable without memory ordering.
 * @note:   This is a relaxed read, which does not impose any memory ordering constraints.
 *            It is useful in interrupt or hot paths where performance is critical and
 *            memory ordering is not required.
 * @param:  var: the atomic variable
 * @return: The value of the atomic variable after the operation.
 */
#define rotaomc_read_relaxed(var)   __atomic_load_n(&(var), __ATOMIC_RELAXED)

/* 加 / 减，返回运算后的新值 */
/**
 * @brief:  Add or subtract a value to/from an atomic variable.
 * @param:  var: the atomic variable
 * @param:  dat: value to write
 * @return: The value of the atomic variable after the operation.
 */
#define rotaomc_add(var, dat)       __atomic_add_fetch(&(var), (dat), __ATOMIC_RELAXED)
#define rotaomc_inc(var)            __atomic_add_fetch(&(var), 1U, __ATOMIC_RELAXED)
#define rotaomc_dec(var)            __atomic_sub_fetch(&(var), 1U, __ATOMIC_RELAXED)

/* 交换并返回旧值。典型用法："取出并清零"，单写者 + 单读者，不需要关中断 */
/**
 * @brief:  Atomically swap the value of an atomic variable with a new value.
 * @note:   This operation is atomic and provides acquire-release semantics. 
 *            It is useful for implementing lock-free data structures and synchronization primitives.
 *            Take and clear, single writer + single reader, no need to disable interrupts.
 * @param:  var: the atomic variable
 * @param:  dat: value to write
 * @return: The value of the atomic variable before the operation.
 */
#define rotaomc_swap(var, dat)      __atomic_exchange_n(&(var), (dat), __ATOMIC_ACQ_REL)

/**
 * @brief:  抢到返回 true 并把标志置 1；已被占用返回 false，标志保持不变。
 *          接口本身不阻塞：抢不到时是重试还是放弃，由调用方按业务语义决定
 *          (必须送达的走重试，尽力而为的直接丢弃)。
 * @note:   0/1 占用标志（替代互斥量的唯一手段
 * @param:  var: the atomic variable
 * @return: 
 */
#define rotaomc_try_claim(var)      (__atomic_exchange_n(&(var), 1U, __ATOMIC_ACQUIRE) == 0U)
#define rotaomc_unclaim(var)        __atomic_store_n(&(var), 0U, __ATOMIC_RELEASE)
#define rotaomc_is_claimed(var)     (__atomic_load_n(&(var), __ATOMIC_ACQUIRE) != 0U)

#else

#define rotaomc_read(var)               (var)
#define rotaomc_write(var, dat)         (var) = (dat)
#define rotaomc_read_seqcst(var)        (var)
#define rotaomc_write_seqcst(var, dat)  ((var) = (dat))

#define rotaomc_read_relaxed(var)       (var)

#define rotaomc_add(var, dat)           ((var) += (dat))
#define rotaomc_inc(var)                ((var)++)
#define rotaomc_dec(var)                ((var)--)

#define rotaomc_swap(var, dat)          __atomic_exchange_n(&(var), (dat), __ATOMIC_ACQ_REL)

#define rotaomc_try_claim(var)          (__atomic_exchange_n(&(var), 1U, __ATOMIC_ACQUIRE) == 0U)
#define rotaomc_unclaim(var)            __atomic_store_n(&(var), 0U, __ATOMIC_RELEASE)
#define rotaomc_is_claimed(var)         (__atomic_load_n(&(var), __ATOMIC_ACQUIRE) != 0U)

#endif /* ROTATOMIC_USE */

#endif /* ROT_ATOMIC_H */
