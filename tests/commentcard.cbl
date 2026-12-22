       IDENTIFICATION DIVISION.
       PROGRAM-ID. COMMENTC.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01 LONG-RECEIVING-FIELD PIC X(70).
       PROCEDURE DIVISION.
           MOVE 'A long literal used to exercise emitted comments'
               TO LONG-RECEIVING-FIELD.
           GOBACK.
