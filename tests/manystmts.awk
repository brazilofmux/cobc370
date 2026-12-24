BEGIN {
    print "       IDENTIFICATION DIVISION."
    print "       PROGRAM-ID. MANYMOVE."
    print "       DATA DIVISION."
    print "       WORKING-STORAGE SECTION."
    print "       01 DESTINATION-VALUE PIC S9(9) COMP."
    print "       PROCEDURE DIVISION."
    for (i = 0; i < count; i++)
        print "           MOVE 1 TO DESTINATION-VALUE."
}
