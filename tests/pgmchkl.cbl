      * A program check in the last instruction of a statement: the PSW is
      * already at the next statement, and the line reported is this one's.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. PGMCHKL.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  W.
           02  W-A             PIC X(3)  VALUE 'ABC'.
           02  W-N REDEFINES W-A PIC S9(5) COMP-3.
       PROCEDURE DIVISION.
       MAIN-P.
           DISPLAY 'BEFORE THE BAD ADD'.
           ADD 1 TO W-N.
           DISPLAY 'AFTER THE BAD ADD'.
           STOP RUN.
