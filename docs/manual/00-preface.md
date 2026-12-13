# Preface {-}

COBC370 is a COBOL compiler for MVS 3.8j.  It runs on MVS itself, as the
load module COBC370 in the procedure COBCCLG, and on Linux, macOS and
Windows as `cobc370`, the host compiler.  The two are the same program
and write the same assembler, byte for byte.  The assembler goes to the
system's own IFOX00, and the system's linkage editor makes the load
module.  The run time a program needs is generated into it:
`SYS1.COBLIB` is never used.

This manual describes the language COBC370 accepts and what its
programs do.  It is written for someone who already knows COBOL, most
likely IBM's ANS COBOL, the compiler IKFCBL00 that came with OS/360 and
that TK4- and TK5 still carry.  It is not a tutorial.

**This manual is a draft.**  The compiler is complete for what it sets
out to do (section 1.1), and the manual is new: its chapters are being
written one at a time.  Where the manual and the compiler disagree,
report it, and say which one you think is wrong.

## Three languages {-}

Three definitions of COBOL matter here, and this manual names them
throughout:

COBOL-74
:   ANSI X3.23-1974, *American National Standard Programming Language
    COBOL*: the standard of the machine's own era, and the language
    COBC370 implements.  On a matter of meaning, the 1974 text decides
    wherever it speaks.  Its full text is public as the federal
    adoption FIPS PUB 21-1.

IKFCBL00
:   IBM's ANS COBOL as installed on MVS 3.8j (*IBM OS Full American
    National Standard COBOL*, GC28-6396).  It is a compiler of the 1968
    standard with IBM's own additions, and it is the COBOL of most
    programs written for this system.  COBC370 also accepts IBM's
    additions that such programs use, and wherever the 1974 text is
    silent, COBC370 does what IKFCBL00 does on the same system,
    measured there.

COBOL-85
:   ANSI X3.23-1985, the standard after this one.  COBC370 refuses its
    new language on purpose, with a message that says so (section
    1.7).  COBOL-85's new reserved words break COBOL-74 programs, and
    COBOL-85 compilers are not hard to find elsewhere.

The rule that joins them is: **1974 where 1974 speaks, then
IKFCBL00.**  COBC370 takes IBM's language beyond the standard where a
program written for IBM needs it, but never in a way that changes what
a COBOL-74 program means.

## How this manual is checked {-}

Every example marked as a program in this manual is compiled by the
host compiler each time COBC370's tests run (`make -C src test`,
through `bin/cobc-manual check`), and held to the return code the text
gives it.  An example said to be refused is checked to be refused, with
the message quoted.  An example said to compile is checked to compile
without a message of any kind.  An example shown with its output was
run on MVS 3.8j, and its output is what the program printed there
(`bin/cobc-manual run`).

## Citations {-}

The standard is cited by its own part and section numbers, as FIPS
PUB 21-1 prints them: II-68 is page 68 of part II, the Nucleus, and
2.5.5 a section of a module's chapter.  IBM's manuals are cited by
order number.  Neither is quoted at length here; read them for the
full text.
