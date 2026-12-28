# Using COBC370

COBC370 reads a COBOL program and writes S/370 assembler.  The
system's assembler, IFOX00, makes an object module of it, the linkage
editor a load module, and the load module runs as any other program
does.  There is no run-time library to install: what a program needs
is generated into it.

The compiler is one program in two places.  On MVS it is the load
module COBC370; on a host it is `cobc370`.  For the same source they
write the same assembler, byte for byte, so a program may be compiled
on either and assembled on MVS.

## Compiling and running on MVS

The procedure COBCCLG, which comes with COBC370, compiles, assembles,
links and runs a program in one job:

| Step | Program | What it does |
|---|---|---|
| COBC | COBC370 | the COBOL source to assembler, on SYSPUNCH |
| ASM | IFOX00 | the assembler to an object module |
| LKED | IEWL | the object module to a load module |
| GO | the program | runs it |

The steps after COBC test its return code as IBM's COBUCLG tests
IKFCBL00's, `COND=(5,LT,COBC)`: a compile that ends with warnings (4)
goes on, and one that ends with a caution or an error (8 or more)
stops.  The procedure's source names two data sets to be set to where
COBC370 and the COBOL source live; then:

```
//RUN      EXEC COBCCLG,MEM=PAYROLL
//GO.SYSIN DD *
...data for ACCEPT...
/*
```

The compile step needs `REGION=8192K`.  COBC370's tables take about
5 MB, and it will not start in less.  IFOX00 must be given
`PARM='OBJ,NODECK'`: without OBJ it assembles cleanly and writes
nothing, and ends 16 with IFO257.

## The compile step

| DD | What it is |
|---|---|
| SYSIN | the COBOL source: a data set, FB 80 |
| SYSPUNCH | the assembler: FB 80 |
| SYSLIB | the libraries `COPY` reads members from (section 2.4) |
| SYSTERM | the compiler's messages |

SYSIN must be a data set, not `DD *`.  The compiler opens it by name,
the run time of the C library it is written in already holds it, and
a second open of an instream data set is the one thing JES2 refuses
(an 013-C0 abend).  Copy instream source to a temporary data set first
with IEBGENER.

The EXEC statement's PARM carries the compiler's options.  There is
one that matters on MVS: `PARM='-s'` leaves out the line table and the
program-check exit (section 2.6).

## The source program

A program is written in the reference format of the standard: card
images of 80 columns.

| Columns | Area |
|---|---|
| 1-6 | sequence number: anything, ignored |
| 7 | indicator: blank, `*`, `/`, `-` or `D` |
| 8-11 | area A |
| 12-72 | area B |
| 73-80 | identification: anything, ignored |

In column 7, `*` and `/` make the line a comment (`/` asks a listing
for a new page, and COBC370 writes no listing); `-` continues the
previous line's literal or word; and `D` marks a debugging line.  The
Debug module is at its null level, so a debugging line is a comment
whether or not `WITH DEBUGGING MODE` is written.

COBC370 is not strict about the areas.  It takes a name followed by a
period at the start of a sentence as a paragraph-name in either area,
and a statement may begin in area A.  The standard's rules about the
areas are worth following anyway, for any other compiler that reads
the program.

Words may be in lower case, and a nonnumeric literal may be in double
quotes as well as single.  A tab is one column, as anything else in
the line is, so source written with tabs must have them expanded
first.

A long nonnumeric literal is continued as the standard says: the
literal runs to column 72 without its closing quote, and the next line
has `-` in column 7 and a quote before the rest.  Every column up to 72
is part of the literal, blanks too, whether or not the file holds them:
here the first line ends in column 71, and the blank in column 72 is
the space between `IT` and `GOES`.

```{.cobol .body .compile .run}
       PROCEDURE DIVISION.
           DISPLAY 'THE LITERAL IS TOO LONG FOR ONE LINE OF TEXT, SO IT
      -        'GOES ON HERE'.
           STOP RUN.
```

```{.output}
THE LITERAL IS TOO LONG FOR ONE LINE OF TEXT, SO IT GOES ON HERE
```

## COPY

`COPY member` reads the member from SYSLIB, which may be a
concatenation of libraries.  `COPY member OF library` reads it from
the DD statement named `library` instead.  A member name is at most 8
characters, as a PDS member's is, and so is a library's DD name.

The host compiler looks for the member in each directory given by
`-I`, in order, then beside the program, then in the current
directory.  In each it tries the member's name in upper case, bare and
with the suffixes `.cpy`, `.CPY`, `.cob`, `.COB`, `.cbl` and `.txt`,
then the same in lower case, so a copybook stored as `custrec.cpy` is
found by `COPY CUSTREC`.  `OF library` names a subdirectory of each of
those directories.

`REPLACING` changes the text as it is copied:

```
COPY member REPLACING {operand-1 BY operand-2} ... .
```

An operand is a word, a literal, an identifier with its qualifiers and
subscripts, or pseudo-text, which is any text between `==` and `==`.
Operand-1 matches whole words of the member, whatever the spacing and
the line ends between them; a comma or a semicolon there counts as a
space.  A PICTURE string is one word: `REPLACING X BY Y` leaves
`PIC X(5)` alone but changes `PIC X`, where IKFCBL00 changes neither.
At each word the pairs are tried in the order written, and what
is put in is not looked at again.  Pseudo-text after `BY` may be empty,
which takes the matched words out.

Parentheses and colons are words of their own, so part of a name can be
replaced if the member marks it: `==:TAG:== BY ==CUST==` makes
`CUST-NAME` of `:TAG:-NAME`.

## Messages and return codes

Each message names the source and the line, then says what it found.
On MVS the source is `dd:SYSIN`, and the messages go to SYSTERM:

```
dd:SYSIN:5: caution: the VALUE has more integer digits than its
PICTURE; the high-order digits are dropped
dd:SYSIN:7: undeclared identifier 'NOSUCH'
dd:SYSIN: 1 error; nothing generated
```

(Each message is one line; the two here are broken to fit the page.)
A warning says `warning:` and a caution `caution:`; an error says
neither.  Every error in a program is reported, not only the first,
and the compile ends with how many there were.

The return code is the worst of the compile's messages, on IKFCBL00's
scale:

| Code | Meaning |
|---|---|
| 0 | a clean compile |
| 4 | warnings: the program as written, with something worth saying |
| 8 | cautions: the compiler made something of a doubtful entry; the assembler is written |
| 12 | errors: no assembler is written |
| 16 | no compile at all: a table of the compiler's is full, the source or SYSPUNCH cannot be opened, or the compiler failed |

A warning (4):

```{.cobol .body .warn expect="the last sentence has no period"}
       PROCEDURE DIVISION.
           DISPLAY 'NO PERIOD AFTER THIS'
           STOP RUN
```

An error (12):

```{.cobol .body .refuse expect="undeclared identifier 'NOSUCH'"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  N               PIC 9(3).
       PROCEDURE DIVISION.
           MOVE NOSUCH TO N.
           STOP RUN.
```

A program that reaches a limit of the compiler's own, such as a table
of names or of literals that is full, ends 16 with the message `...: a
limit of this compiler`.  Appendix A lists the limits.

## Running the program

A COBC370 program uses these DD statements in the GO step:

| DD | What it is |
|---|---|
| SYSOUT | `DISPLAY` writes here: FBA, 121 bytes, so 120 print positions |
| SYSIN | `ACCEPT` reads here, one 80-column card at a time |
| SYSUDUMP | a dump, if the program abends |

and each file's own DD statement, named by its `ASSIGN` clause
(chapter 8).  A line of `DISPLAY` longer than 120 characters goes on
to the next line.  `ACCEPT` after the last card of SYSIN leaves its item as it was, as
IKFCBL00 does.
`DISPLAY UPON CONSOLE` writes to the operator, and `ACCEPT FROM
CONSOLE` asks the operator for a reply.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  CARD            PIC X(20).
       PROCEDURE DIVISION.
           ACCEPT CARD.
           DISPLAY 'FIRST  [' CARD ']'.
           ACCEPT CARD.
           DISPLAY 'SECOND [' CARD ']'.
           ACCEPT CARD.
           DISPLAY 'THIRD  [' CARD ']'.
           STOP RUN.
```

```{.input}
ALPHA
BETA
```

```{.output}
FIRST  [ALPHA               ]
SECOND [BETA                ]
THIRD  [BETA                ]
```

**The PARM.**  A main program receives the EXEC statement's PARM as
IKFCBL00's does: through `PROCEDURE DIVISION USING`, as a halfword
length and the text.

```{.cobol .body .compile .run parm="HELLO"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  N               PIC 99.
       LINKAGE SECTION.
       01  PARM-AREA.
           05  PARM-LENGTH PIC S9(4) COMP.
           05  PARM-TEXT   PIC X(5).
       PROCEDURE DIVISION USING PARM-AREA.
           MOVE PARM-LENGTH TO N.
           DISPLAY 'LENGTH ' N.
           DISPLAY 'TEXT   ' PARM-TEXT.
           STOP RUN.
```

```{.output}
LENGTH 05
TEXT   HELLO
```

**Switches.**  The eight switches `UPSI-0` to `UPSI-7` (or `SWITCH-0` to
`SWITCH-7`) named in `SPECIAL-NAMES` are set from the PARM, as IBM's
later compilers take them: `PARM='/UPSI(10100000)'`, leftmost being
`UPSI-0`.  Without that in the PARM, all eight are off.  IKFCBL00 has
no switches at all.

```{.cobol .body .compile .run parm="/UPSI(10000000)"}
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SPECIAL-NAMES.
           UPSI-0 IS YEAR-END-SWITCH
               ON STATUS IS YEAR-END.
       PROCEDURE DIVISION.
           IF YEAR-END DISPLAY 'YEAR-END RUN'
           ELSE DISPLAY 'ORDINARY RUN'.
           STOP RUN.
```

```{.output}
YEAR-END RUN
```

**The return code.**  The program ends with the value of
`RETURN-CODE`, which the program may set, and which each `CALL` sets
to what the called program returned.

**A program check.**  When an instruction checks, as it does on bad
packed data, the program writes to the job log, beside the
system's abend message, where in the source it was:

```
COBC370: PROGRAM CHECK 0C7 LINE 00012 OFFSET 0003F8
```

and ends with the completion code U3007: 3000 and the interruption
code, 7 here.  The line table that makes this possible costs about
four bytes a statement and a 250-byte exit in the module.  A program
compiled with `-s` has neither, and abends S0C7 as an IKFCBL00 program
does.

## The host compiler

```
cobc370 program.cbl [-o program.asm] [-s] [-I dir]...
        [-MMD [-MF file] [-MT target] [-MP]]
```

| Option | What it does |
|---|---|
| `-o file` | where the assembler goes; else the standard output |
| `-s` | leave out the line table and the program-check exit |
| `-I dir` | a directory to look for `COPY` members in; may be repeated |
| `-MMD` | also write a `make` rule: the assembler depends on the source and every copybook the compile opened |
| `-MF file` | where that rule goes; else the output's name with `.d` |
| `-MT target` | the rule's target; else the output |
| `-MP` | an empty rule for each copybook, so a deleted one does not stop `make` |

The messages go to the standard error and the return code is the
compiler's, as on MVS.  The assembler is plain text, and goes to MVS
as any card deck does: submitted in a job as the assembler's `SYSIN DD
*`, or sent to a data set first.
