       IDENTIFICATION DIVISION.
       PROGRAM-ID. BADRESV.
      * A reserved word of COBOL-74 as a data-name and as a
      * paragraph-name: I-4.2.2.1 says a user-defined word is not one.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  HEADING PIC X(10).
       PROCEDURE DIVISION.
       LIMIT.
           MOVE 'X' TO HEADING.
           STOP RUN.
