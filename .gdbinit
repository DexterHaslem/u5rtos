# Bare-metal sparc64: gdb only picks its 64-bit sparc layout through an OS ABI,
# so borrow Linux's (it only affects register layout here).
set osabi GNU/Linux
set breakpoint pending on
# break kmain
