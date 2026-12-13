       IDENTIFICATION DIVISION.
       PROGRAM-ID. BADLLIT.
      * A numeric literal of 19 digits: I-4.2.3.2 allows 18.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  A PIC 9(18).
       PROCEDURE DIVISION.
           MOVE 1234567890123456789 TO A.
           STOP RUN.
