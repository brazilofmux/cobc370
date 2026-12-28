# Appendix A: Limits {-}

Three kinds of limit appear here.  The **language's** limits are the
standard's or IBM's, and a program that passes one is wrong: COBC370
refuses it with return code 12.  The **compiler's**
limits are the sizes of COBC370's own tables; a program that fills one
is not wrong, but it ends the compile with return code 16 and the
message `...: a limit of this compiler`.  The last kind are **sizes not
implemented**: statements the language allows but COBC370 does not
compile beyond a size, each refused with a message that says so.

Every limit in the compiler's own tables is far beyond the programs it
has been measured on: of the thousand programs in its test corpus, none
reaches one.  A program that does should be reported; the tables are
easy to enlarge.

## The language's limits {-}

| What | Limit |
|---|---|
| A user-defined word: a data-name, paragraph-name, file-name and so on | 30 characters |
| A numeric item, a numeric literal | 18 digits |
| A nonnumeric literal | 120 characters |
| Levels of `OCCURS`, and so of subscripts or indexes | 3 |
| `ADVANCING integer LINES` | 0 to 60 |
| A segment-number | 0 to 99 |
| `SEGMENT-LIMIT` | 1 to 49 |
| Level-numbers | 01 to 49, 66, 77 and 88 |

A literal past the limit is refused where it is written:

```{.cobol .body .refuse expect="at most 18 digits"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  N               PIC 9(18).
       PROCEDURE DIVISION.
           MOVE 1234567890123456789 TO N.
           STOP RUN.
```

So is a name.

```{.cobol .body .refuse expect="data name too long"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  A-NAME-OF-THIRTY-ONE-CHARACTERS PIC X.
       PROCEDURE DIVISION.
           STOP RUN.
```

Three more sizes are not refused.  A program-name, and the name a
`CALL` gives, is cut to its first 8 characters, the length of a
member name on MVS.  An intermediate result in arithmetic is held to
31 digits, the most a packed-decimal operand has (section 5.6).  And
`DISPLAY` writes lines of 120 characters, continuing a longer one on
the next line.

## The compiler's limits {-}

**Data.**

| What | Limit |
|---|---|
| Data description entries, 88s, indexes and the compiler's own included | 16384 |
| Levels of groups within a record | 32 |
| Files | 64, or fewer when their work areas fill the 8K for constants |
| Items in the LINKAGE SECTION; names in `PROCEDURE DIVISION USING` | 64 |
| Tables with `INDEXED BY`; tables with `OCCURS DEPENDING ON` | 16 of each |
| `ASCENDING` and `DESCENDING KEY` items on one table | 8 |
| Alphabet-names; mnemonic-names | 16 of each |

**Procedures.**

| What | Limit |
|---|---|
| Paragraphs and sections | 4096 |
| Statements, paragraph-names and the compiler's own included | 24576; 49152 with `-s` |
| Conditions; operands and operators in expressions | 32768 of each |
| `PERFORM` statements | 16384 |
| Declarative sections; files named in one `USE` | 16; 8 |
| Levels of qualification, `A OF B OF C` | 10 |
| Nesting of parentheses in an expression | 5; 7 when the expression is floating point |
| `WHEN` phrases on one `SEARCH`; keys in a `SEARCH ALL` condition | 8; 8 |
| Receivers in one `SET` | 16 |
| Clauses in one `INSPECT`; operands in one of its phrases | 64; 16 |
| Arguments of one `CALL` | 64 |
| Operands of all `DISPLAY`, `CALL` and `GO TO DEPENDING` statements together | 8192 |
| Operands of all `STRING` and `UNSTRING` statements together | 2048 |
| `MERGE` statements; files in one `USING` | 16; 16 |

**The Report Writer.**

| What | Limit |
|---|---|
| Reports | 4 |
| Report groups, in all reports | 32 |
| Report lines; report fields | 128; 512 |
| Sum counters; `SUM` operands of one item | 64; 8 |
| `UPON` names of one item | 16 |
| Levels in `CONTROL` | 9 |

**The source and the object program.**

| What | Limit |
|---|---|
| Nesting of `COPY` | 4 |
| Pairs in one `REPLACING` | 16 |
| Numeric constants; nonnumeric constants | 2048 of each |
| Fullword constants; halfword constants; edit patterns | 1024; 256; 64 |
| Code blocks of 4096 bytes | 8192 |
| Errors reported before the compile stops | 30 |

## Sizes not implemented {-}

These the language allows, and COBC370 refuses past the size shown:

| What | Size |
|---|---|
| A divisor or a multiplier | 15 digits |
| The receiver of a `MOVE` that is edited or `JUSTIFIED` | 256 bytes |
| An operand of `INSPECT` | 4095 bytes |
| An item compared with `ALL` and a literal of two or more characters | 256 bytes |
| A control data item of the Report Writer | 256 bytes |
| A `MERGE` key | 16 digits, if it is `DISPLAY` |

## Storage {-}

The program's data is laid out in one area addressed with 24 bits, so
the WORKING-STORAGE SECTION and the file areas together stay under 16
megabytes, and the GO step's `REGION` must hold them along with the
code and the buffers.  An item without a VALUE clause is assembled as
spaces, so a large WORKING-STORAGE makes a large object deck: the
compile's `SYSGO` data set needs room for it.
