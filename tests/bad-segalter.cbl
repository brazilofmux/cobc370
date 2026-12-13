       IDENTIFICATION DIVISION.
       PROGRAM-ID. BADSEGAL.
      * ALTER of a GO TO in an independent segment from another
      * segment: II-58 general rule 2; IKFCBL00 refuses it too
      * (IKF4098I-E).
       PROCEDURE DIVISION.
       MAIN-LINE SECTION.
       M1.
           ALTER P60 TO PROCEED TO P60X.
           PERFORM S60.
           STOP RUN.
       S60 SECTION 60.
       P60.
           GO TO P60Y.
       P60X.
           DISPLAY 'X'.
       P60Y.
           EXIT.
