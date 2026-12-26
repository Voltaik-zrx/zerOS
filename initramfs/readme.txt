ZerOS read-only Zerofs initramfs.

/bin contains static ring-3 ELF programs (init, child, sh, cat, ls).
Use the kernel shell command "sh" or "run sh" to start the user shell.
The filesystem is read-only for now; writable ramfs/Zerofs comes next.
