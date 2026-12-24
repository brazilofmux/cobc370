      * Zero in a picture with no 9: all fill, but with asterisks the
      * decimal point stays.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. STARZERO.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SOURCE-COMPUTER. IBM-370.
       OBJECT-COMPUTER. IBM-370.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  Z PIC S9(5)V99 COMP-3 VALUE ZERO.
       01  E1 PIC **,***.**.
       01  E2 PIC $**,***.**.
       01  E3 PIC **,***.**-.
       01  E4 PIC **,***.**+.
       01  E5 PIC $**,***.**CR.
       01  E6 PIC *****.
       01  E8 PIC ZZ,ZZZ.ZZ.
       01  E9 PIC $ZZ,ZZZ.ZZ-.
       01  EB PIC **B***.**.
       01  EC PIC +**,***.**.
       01  ED PIC **,***.99.
       PROCEDURE DIVISION.
       MAIN-P.
           MOVE Z TO E1.
           DISPLAY 'E1(' E1 ')'.
           MOVE Z TO E2.
           DISPLAY 'E2(' E2 ')'.
           MOVE Z TO E3.
           DISPLAY 'E3(' E3 ')'.
           MOVE Z TO E4.
           DISPLAY 'E4(' E4 ')'.
           MOVE Z TO E5.
           DISPLAY 'E5(' E5 ')'.
           MOVE Z TO E6.
           DISPLAY 'E6(' E6 ')'.
           MOVE Z TO E8.
           DISPLAY 'E8(' E8 ')'.
           MOVE Z TO E9.
           DISPLAY 'E9(' E9 ')'.
           MOVE Z TO EB.
           DISPLAY 'EB(' EB ')'.
           MOVE Z TO EC.
           DISPLAY 'EC(' EC ')'.
           MOVE Z TO ED.
           DISPLAY 'ED(' ED ')'.
           STOP RUN.
