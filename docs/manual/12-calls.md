# Calling other programs

A program may call another, compiled separately, and pass it data.  The
**calling program** names the **called program** in a CALL statement,
with the items it shares.  The called program describes those items in
its LINKAGE SECTION and names them in its PROCEDURE DIVISION header,
then returns with EXIT PROGRAM.  The programs that run together, the
main program and those it calls, directly or not, are a **run unit**.

## The called program

```
DATA DIVISION.
...
LINKAGE SECTION.
{77 | 01} data-name-1 ...
...
PROCEDURE DIVISION [USING data-name-1 [data-name-2] ...].
```

The LINKAGE SECTION comes after WORKING-STORAGE and describes the items
the caller passes, with 01 and 77 entries, and their subordinates, as
in WORKING-STORAGE.  It takes no storage of its own: each 01 or 77 item
named in the USING phrase of the PROCEDURE DIVISION header is the
caller's item in the same position of its CALL.  The correspondence is
by position, not by name, and the two descriptions should be the same
size and layout, since nothing checks them against each other.  A
VALUE clause on a LINKAGE item means nothing, since the item's storage
is the caller's; COBC370 warns and treats it as a comment.  A level 88
condition-name's VALUE works there as anywhere.

A linkage item not named in the USING phrase has no storage, and must
not be used.  Index-names are never shared: each program has its own.

The called program's WORKING-STORAGE is its own, and keeps its values
from one CALL to the next, until a CANCEL (below).

## CALL

```
CALL {literal-1 | identifier-1}
    [USING data-name-1 [data-name-2] ...]
    [ON OVERFLOW imperative-statement]
```

**CALL literal** names the program by its PROGRAM-ID.  The linkage
editor puts the called program into the same load module as the
caller, so it must be in the linkage editor's input or its SYSLIB.
**CALL identifier** takes the name from an alphanumeric item of up to 8
characters at run time, and loads the program when it is first called,
from the job's libraries: STEPLIB, JOBLIB or the link list.  A program
loaded so stays loaded until a CANCEL.

A program name is the first 8 characters of the PROGRAM-ID, with each
hyphen made a zero, and a leading digit made a letter (1 is A, 2 is B,
and so on, 0 is J).  The literal in a CALL and in a CANCEL is made into
a name by the same rules, so `CALL 'TAX-CALC'` calls the program whose
PROGRAM-ID is TAX-CALC, as TAX0CALC.

The **USING** phrase lists the caller's items, as many as the called
program's USING phrase has, in the same order.  Each is passed by its
address, so whatever the called program stores in it, the caller sees.
The 1974 standard allows only 01 and 77 items; COBC370 and IKFCBL00
also allow subordinate items and subscripted ones.  A literal can't be
passed.  BY CONTENT, BY VALUE and RETURNING are COBOL-85 and are
refused by name.

**ON OVERFLOW** runs its imperative statement when the called program
can't be brought into memory, and then nothing is called.  On MVS that
means a CALL identifier whose program can't be loaded, most often
because it isn't in any of the job's libraries.  A CALL literal is
linked in before the program runs, so its overflow never happens.
Without ON OVERFLOW, a program that can't be loaded ends the run with
abend S806.  IKFCBL00 has neither CALL identifier nor ON OVERFLOW.

### Return codes

The called program's return code, in register 15, is left in IBM's
special register **RETURN-CODE**, `PIC S9(4) COMP`, after each CALL.
A COBOL program sets its own return code by moving a value to
RETURN-CODE before it returns.  The main program's RETURN-CODE is the
step's condition code, so a main program that calls and never sets
RETURN-CODE ends with its last callee's return code, as under IKFCBL00.

## Returning

```
EXIT PROGRAM.
GOBACK.
```

**EXIT PROGRAM** returns from a called program to its caller, at the
statement after the CALL.  The standard wants it alone in its
paragraph; COBC370 does not insist.  In a main program it does nothing,
as EXIT does.  A program is the main one if the system started it, and
called if another program did, whether or not it has a USING phrase.

**GOBACK**, IBM's statement, returns too, and in a main program ends the
run, as STOP RUN does.  A program that runs off its end does the same.
**STOP RUN** in a called program ends the whole
run unit, not only the called program, as it does under IKFCBL00.  The
step's condition code is the RETURN-CODE of the program that stopped.
Files still open are closed by the system as the step ends.

A called program must not call its caller, directly or not: the
programs are not reentrant.

## CANCEL

```
CANCEL {literal-1 | identifier-1} ...
```

CANCEL releases a program loaded by CALL identifier.  The next CALL of
it loads it again, in its initial state: its WORKING-STORAGE is as its
VALUE clauses set it, and its altered GO TOs are as written.  Canceling
a program not loaded, or already canceled, does nothing.  A program
called by a CALL literal is part of the caller's load module, and
CANCEL does not reset it.  CANCEL is a 1974 statement; IKFCBL00 does
not have it.

## On MVS

Each program is compiled and assembled alone.  For a CALL literal, the
linkage editor needs the called program's object or load module: put
it in the same SYSLIN, or in a library on SYSLIB, from which the
linkage editor takes any program the caller names that SYSLIN doesn't
hold.  For a CALL identifier, the called program is linked into a load
library of its own, under its program name, and the library is the GO
step's STEPLIB.  The examples here are run that second way, with the
library also as SYSLIB, so either kind of CALL finds its program:

```
//LKED.SYSLMOD DD DSN=&&SUBS(ADDTAX),DISP=(NEW,PASS),UNIT=SYSDA,
//             SPACE=(TRK,(20,10,5))
...
//LKED.SYSLIB  DD DSN=&&SUBS,DISP=(OLD,PASS)
//GO.STEPLIB   DD DSN=&&SUBS,DISP=(OLD,PASS)
```

Each program has the COBC370 runtime routines in it.  When they are
linked together, the linkage editor keeps the first copy of each and
quietly drops the others.

## An example

ADDTAX adds tax to an amount it is passed, at a rate it is passed, and
counts its calls in its WORKING-STORAGE.

```{.cobol .compile .sub}
       IDENTIFICATION DIVISION.
       PROGRAM-ID. ADDTAX.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  CALLS               PIC S9(4) COMP VALUE 0.
       LINKAGE SECTION.
       01  RATE                PIC V999.
       01  BILL.
           05  AMOUNT          PIC 9(5)V99.
           05  TAX             PIC 9(5)V99.
           05  TOTAL           PIC 9(5)V99.
           05  CALL-NUMBER     PIC 99.
       PROCEDURE DIVISION USING RATE BILL.
       ADD-IT.
           ADD 1 TO CALLS.
           MOVE CALLS TO CALL-NUMBER.
           COMPUTE TAX ROUNDED = AMOUNT * RATE.
           ADD AMOUNT TAX GIVING TOTAL.
           IF TOTAL > 1000
               MOVE 4 TO RETURN-CODE
           ELSE
               MOVE 0 TO RETURN-CODE.
       DONE.
           EXIT PROGRAM.
```

The main program calls it by name and by an identifier, cancels it, and
calls a program that isn't there.

```{.cobol .body .compile .run calls="ADDTAX"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  TAX-RATE            PIC V999 VALUE .075.
       01  INVOICE.
           05  AMOUNT          PIC 9(5)V99.
           05  TAX             PIC 9(5)V99.
           05  TOTAL           PIC 9(5)V99.
           05  CALL-NUMBER     PIC 99.
       01  PROGRAM-NAME        PIC X(8) VALUE 'ADDTAX'.
       01  SHOW-TOTAL          PIC ZZ,ZZ9.99.
       01  SHOW-RC             PIC 9.
       PROCEDURE DIVISION.
       START-UP.
           MOVE 100.00 TO AMOUNT.
           CALL 'ADDTAX' USING TAX-RATE INVOICE.
           PERFORM SHOW-IT.
           MOVE 2000.00 TO AMOUNT.
           CALL PROGRAM-NAME USING TAX-RATE INVOICE.
           PERFORM SHOW-IT.
           CALL PROGRAM-NAME USING TAX-RATE INVOICE.
           PERFORM SHOW-IT.
           CANCEL PROGRAM-NAME.
           CALL PROGRAM-NAME USING TAX-RATE INVOICE.
           PERFORM SHOW-IT.
           MOVE 'NOSUCH' TO PROGRAM-NAME.
           CALL PROGRAM-NAME USING TAX-RATE INVOICE
               ON OVERFLOW DISPLAY 'NOSUCH IS NOT THERE'.
           MOVE 0 TO RETURN-CODE.
           STOP RUN.
       SHOW-IT.
           MOVE TOTAL TO SHOW-TOTAL.
           MOVE RETURN-CODE TO SHOW-RC.
           DISPLAY 'CALL ' CALL-NUMBER ' TOTAL ' SHOW-TOTAL
               ' RETURN CODE ' SHOW-RC.
```

```{.output}
CALL 01 TOTAL    107.50 RETURN CODE 0
CALL 01 TOTAL  2,150.00 RETURN CODE 4
CALL 02 TOTAL  2,150.00 RETURN CODE 4
CALL 01 TOTAL  2,150.00 RETURN CODE 4
NOSUCH IS NOT THERE
```

The CALL literal and the CALL identifier reach different copies of
ADDTAX.  The CALL literal's copy was linked into the main program's
load module.  The CALL identifier loads its own copy from STEPLIB, so
its count starts at 1 again, and starts over after the CANCEL.  The
main program moves 0 to RETURN-CODE at the end, or the step would end
with condition code 4, ADDTAX's last.
