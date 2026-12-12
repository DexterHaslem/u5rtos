# os for sun ultra5

this is a simple hobby os for for the sun ultra5 (sparc64/sun4u), 
primarily designed for booting on a *real* ultra5. 

the ultra5 is one of the last desktop-grade workstations with
nearly completely open hardware. this made it very appealing for
me to create a minimal os to write some oldschool drivers. 
these machines still work fine if you can live without USB :-)


## 12/11/2026 booting!
<img src="ultra5_boot.jpg" alt="Alt text" width="1080">


## what's currently implemented
Core OS:
- obp boot and client interface
- basic scheduler with tasks and sync primitives
- phys mem allocator + kmalloc and MMU
- timer w udelay/poll timeouts
- trap handling, fault handling and stack guards
- simple shell and test commands

Drivers:
- su uarts and sun keyboard & mouse
- i8042 ps/2 keyboard (from qemu bringup)
- PCI enumeration from OBP
- IOMMU with DMA
- CMD646 IDE driver (dma per drive mwdma)
- *mach64* OBP framebuffer console (and qemu vga from bringup)

WIP:
- payload bundles in kernel (for 'user' programs/userspace)
- sun label & fs creation
- hme / happymeal ethernet driver
- audio codec driver
- ATAPI and ISO9660 cdrom crap
- network stack (lwip)
- mach64 2D acceleration


