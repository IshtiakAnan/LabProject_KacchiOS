# 🍚 kacchiOS

A minimal, educational baremetal operating system designed for teaching OS fundamentals.

[![License](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Build](https://img.shields.io/badge/build-passing-brightgreen.svg)]()
[![Platform](https://img.shields.io/badge/platform-x86-lightgrey.svg)]()

## 📖 Overview

kacchiOS is a simple, bare-metal operating system built from scratch for educational purposes. It provides a clean foundation for students to learn operating system concepts by implementing core components themselves.

### Current Features

- ✅ **Multiboot-compliant bootloader** - Boots via GRUB/QEMU
- ✅ **Serial I/O driver** (COM1) - Communication via serial port
- ✅ **Heap and stack allocation** - First-fit allocator with splitting and coalescing
- ✅ **Process manager** - Process table, creation, state transitions, exit and stack cleanup
- ✅ **Preemptive scheduler** - Priority round-robin, configurable quantum and aging
- ✅ **Inter-process communication** - Bounded per-process message queues
- ✅ **Serial shell process** - Interactive command shell (`ps`, `mem`, `memtest`, `ipc`, `schedtest`, `bg`, `kill`, `quantum`, `ticks`)
- ✅ **Basic string utilities** - Essential string operations

## 🚀 Quick Start

### Prerequisites

```bash
# On Ubuntu/Debian
sudo apt-get install build-essential qemu-system-x86 gcc-multilib

# On Arch Linux
sudo pacman -S base-devel qemu gcc-multilib

# On macOS
brew install qemu i686-elf-gcc
```

### Build and Run

```bash
# Clone the repository
git clone https://github.com/IshtiakAnan/LabProject_KacchiOS.git
cd LabProject_KacchiOS/src

# Build the OS
make clean
make

# Run in QEMU
make run
```

You should see:
```
========================================
    kacchiOS - Minimal Baremetal OS
========================================
Memory manager initialized.
Heap self-check passed.
Process manager initialized.
Timer interrupt initialized.
Heap manager ready; 100 Hz timer enabled.
Policy: priority round-robin, 10-tick quantum, aging.
Running startup lifecycle + IPC demo...

[demo] lifecycle-test (pid=3) running and returning
[IPC] producer sent 4 messages
[IPC] received message 0
[IPC] received message 1
[IPC] received message 2
[IPC] received message 3
Boot demo complete. Type 'help' for commands.

kacchiOS>
```

After the finite startup demo finishes, the interactive serial shell exposes commands (`help`, `ps`, `mem`, `memtest`, `ipc [n]`, `schedtest`, `bg [prio]`, `kill <pid>`, `quantum [ticks]`, `ticks`) to inspect and test memory management, process lifecycle, scheduling, aging, and IPC.

## 🧠 Kernel components

- `memory.c` initializes a heap after `__kernel_end` using Multiboot v1
  `mem_upper`. `kmalloc` uses aligned first-fit allocation, splitting, and
  coalescing; `kfree` validates and releases allocations. Process stacks use
  the same allocator.
- `process.c` maintains the process table and supports `READY`, `CURRENT`,
  `BLOCKED`, and `TERMINATED` states. Returning from a process entry marks it
  terminated; its stack is reclaimed after the scheduler has switched away.
- `scheduler.c` uses priority-based round-robin selection. Equal effective
  priorities are selected fairly; ready processes gain one priority level per
  50 waiting timer ticks, up to priority 10. The default quantum is 10 ticks.
- `interrupts.c`, `irq.S`, and `context.S` configure the PIT/PIC timer interrupt
  and save/restore kernel execution contexts. The timer runs at 100 Hz in the
  demo.
- IPC uses a fixed-size, bounded queue of 8 `uint32_t` messages per process.
  `process_receive` blocks until a message arrives; sending wakes a blocked
  receiver.

### Interfaces

- Memory: `memory_init`, `kmalloc`, `kfree`, `memory_available`, and
  `memory_get_stats` in `memory.h`.
- Processes: `process_create`, `process_exit`, `process_kill`, `process_get*`,
  `process_state_name`, `process_send`, and `process_receive` in `process.h`.
- Scheduling: `scheduler_set_quantum`, `scheduler_get_quantum`,
  `scheduler_yield`, and `scheduler_ticks` in `scheduler.h`.

The current allocator assumes contiguous, identity-mapped RAM described by
Multiboot v1's basic memory fields. The supplied QEMU targets use 64 MiB RAM;
this is an educational kernel and does not yet support paging, a full
Multiboot memory map, or user/kernel privilege separation.

## 📁 Project Structure

```
kacchiOS/
├── src/
│   ├── boot.S          # Bootloader entry point (Assembly)
│   ├── context.S       # Kernel context switch
│   ├── interrupts.c    # IDT, PIC and PIT initialization
│   ├── interrupts.h    # IRQ initialization and interrupt-state helpers
│   ├── irq.S           # Timer interrupt entry/return
│   ├── kernel.c        # Kernel startup, boot demo, and interactive shell
│   ├── memory.c/.h     # Heap and process stack allocator
│   ├── process.c/.h    # Process table, lifecycle and IPC
│   ├── scheduler.c/.h  # Timer-driven scheduler
│   ├── serial.c/.h     # Serial port driver (COM1)
│   ├── string.c/.h     # String utility functions
│   ├── types.h         # Basic type definitions
│   ├── io.h            # I/O port operations
│   ├── link.ld         # Linker script
│   └── Makefile        # Build system
├── docs/               # Project documentation (Checklist.pdf, Project_Report.pdf, Individual_Contribution.pdf)
├── video/              # Demo video (Demo_Video.mp4)
└── README.md           # This file
```

## 🛠️ Build System

### Makefile Targets

| Command | Description |
|---------|-------------|
| `make` or `make all` | Build kernel.elf |
| `make run` | Run in QEMU (serial output only) |
| `make run-vga` | Run in QEMU (with VGA window) |
| `make debug` | Run in debug mode (GDB ready) |
| `make clean` | Remove build artifacts |

## 📚 Learning Resources

### Recommended Reading

- [XINU OS](https://xinu.cs.purdue.edu/) - Educational OS similar to kacchiOS
- [OSDev Wiki](https://wiki.osdev.org/) - Comprehensive OS development guide
- [The Little OS Book](https://littleosbook.github.io/) - Practical OS development
- [Operating Systems: Three Easy Pieces](https://pages.cs.wisc.edu/~remzi/OSTEP/) - OS concepts textbook

### Related Topics

- x86 Assembly Language
- Memory Management
- Process Scheduling
- System Calls
- Interrupt Handling

## 🤝 Contributing

Contributions are welcome! Please feel free to submit issues and pull requests.

### Guidelines

1. Keep code simple and educational
2. Add comments explaining complex concepts
3. Follow existing code style
4. Test changes in QEMU before submitting

## 📄 License

This project is licensed under the MIT License.

## 👨‍🏫 About

kacchiOS was created as an educational tool for teaching operating system concepts. It provides a minimal, working foundation that students can extend to learn core OS principles through hands-on implementation.

## 🙏 Acknowledgments

- Inspired by XINU OS
- Built with guidance from OSDev community
- Thanks to all students who have contributed
