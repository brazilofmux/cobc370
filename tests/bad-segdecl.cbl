       IDENTIFICATION DIVISION.
       PROGRAM-ID. BADSEGDE.
      * A declarative section numbered 50 or more: IX-4 syntax rule
      * 3. IKFCBL00 warns and takes 0 (IKF1131I-W); so does cobc370.
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT F ASSIGN TO UT-S-F.
       DATA DIVISION.
       FILE SECTION.
       FD  F LABEL RECORDS ARE STANDARD.
       01  R PIC X(80).
       PROCEDURE DIVISION.
       DECLARATIVES.
       D1 SECTION 60.
           USE AFTER ERROR PROCEDURE ON INPUT.
       D1P.
           DISPLAY 'INPUT ERROR'.
       END DECLARATIVES.
       MAIN-LINE SECTION.
       M1.
           STOP RUN.
