      * Tables whose items carry the OCCURS and are signed apart from the
      * last digit, or wider than 16 digits: each reserves its own length
      * and a store stays inside its element.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. TABSIGN.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SOURCE-COMPUTER. IBM-370.
       OBJECT-COMPUTER. IBM-370.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  N PIC S9(4) COMP VALUE +2.
       01  U5 PIC 9(5) VALUE 27384.
       01  S5 PIC S9(5).
       01  T1.
           05  SL PIC S9(5) SIGN LEADING OCCURS 3.
           05  G1 PIC X(4) VALUE 'GRD1'.
       01  T2.
           05  SS PIC S9(4) SIGN TRAILING SEPARATE OCCURS 3.
           05  G2 PIC X(4) VALUE 'GRD2'.
       01  T3.
           05  SP PIC S9(4) SIGN LEADING SEPARATE OCCURS 3.
           05  G3 PIC X(4) VALUE 'GRD3'.
       01  T4.
           05  SW PIC S9(17) OCCURS 3.
           05  G4 PIC X(4) VALUE 'GRD4'.
       01  T5.
           05  UW PIC 9(18) OCCURS 3.
           05  G5 PIC X(4) VALUE 'GRD5'.
       PROCEDURE DIVISION.
       MAIN-P.
           MOVE ZERO TO SL (1) SL (2) SL (3).
           DISPLAY 'T1 ' T1.
           MOVE -123 TO SL (N).
           ADD 45 TO SL (3).
           DISPLAY 'T1 ' T1.
           MOVE ZERO TO SS (1) SS (2) SS (3).
           DISPLAY 'T2 ' T2.
           MOVE -123 TO SS (N).
           ADD 45 TO SS (3).
           DISPLAY 'T2 ' T2.
           MOVE ZERO TO SP (1) SP (2) SP (3).
           DISPLAY 'T3 ' T3.
           MOVE -123 TO SP (N).
           ADD 45 TO SP (3).
           DISPLAY 'T3 ' T3.
           MOVE ZERO TO SW (1) SW (2) SW (3).
           DISPLAY 'T4 ' T4.
           MOVE -123 TO SW (N).
           ADD 45 TO SW (3).
           DISPLAY 'T4 ' T4.
           MOVE ZERO TO UW (1) UW (2) UW (3).
           DISPLAY 'T5 ' T5.
           MOVE -123 TO UW (N).
           ADD 45 TO UW (3).
           DISPLAY 'T5 ' T5.
           MOVE U5 TO S5.
           DISPLAY 'S5 ' S5.
           STOP RUN.
