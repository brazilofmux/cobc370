BEGIN {
    print "       IDENTIFICATION DIVISION."
    print "       PROGRAM-ID. MANYCALL."
    print "       DATA DIVISION."
    print "       WORKING-STORAGE SECTION."
    print "       01 HOOK-NAME PIC X(8) VALUE 'TRACECAL'."
    print "       LINKAGE SECTION."
    print "       01 TRACE-RECORD."
    print "          05 TRACE-COUNT PIC S9(9) COMP."
    print "       PROCEDURE DIVISION USING TRACE-RECORD."
    for (i = 1; i <= count; i++) {
        printf "       TRACE-%04d.\n", i
        printf "           MOVE %d TO TRACE-COUNT\n", 10000 + i
        print "           CALL 'TRACECAL' USING TRACE-RECORD."
    }
    print "           CALL 'NOARG'"
    print "           CALL HOOK-NAME USING TRACE-RECORD HOOK-NAME"
    print "           PERFORM DONE-CHECK"
    print "           GOBACK."
    print "       DONE-CHECK."
    print "           MOVE 0 TO RETURN-CODE."
}
