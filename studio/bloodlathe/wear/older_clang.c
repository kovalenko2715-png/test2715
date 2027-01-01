/* Clang older than 18 takes Blood's word for "check the stack here" as the name of a function.
   This is that function: the Mac's own check. Newer ones never call it. */
__asm__(".text\n.weak_definition \"_inline-asm\"\n.globl \"_inline-asm\"\n.p2align 2\n\"_inline-asm\":\n"
        "adrp x16, ___chkstk_darwin@GOTPAGE\nldr x16, [x16, ___chkstk_darwin@GOTPAGEOFF]\nbr x16\n");
