# Two sentences that all but fill a 4K block, in a large procedure: one with
# 100 literals of 25 bytes, which cannot all stay in the block, and one with
# 60 PERFORMs. 700 more literals of 40 bytes only fit near their uses.
function o(s) { print "           " s }
BEGIN {
    print "       IDENTIFICATION DIVISION."
    print "       PROGRAM-ID. DENSE."
    print "       DATA DIVISION."
    print "       WORKING-STORAGE SECTION."
    print "       01  T PIC X(40)."
    print "       01  C PIC S9(9) COMP VALUE 0."
    print "       01  F PIC X VALUE 'Y'."
    print "       PROCEDURE DIVISION."
    print "       MAIN-P."
    o("IF F = 'Y'")
    for (i = 0; i < 100; i++) o(sprintf("  MOVE 'DENSE LITERAL NUMBER %04d' TO T", i))
    o("  ADD 1 TO C.")
    o("IF T NOT = 'DENSE LITERAL NUMBER 0099' DISPLAY 'FAIL 1'.")
    o("IF F = 'Y'")
    for (i = 0; i < 60; i++) o("  PERFORM Q" (i % 6))
    o("  ADD 1 TO C.")
    o("PERFORM Q0 THRU Q3 3 TIMES.")
    o("PERFORM Q8 THRU Q9.")
    o("PERFORM Q8.")
    o("PERFORM FILLER-P.")
    o("IF T NOT = 'LITERAL 0699' DISPLAY 'FAIL 2'.")
    o("IF C = 79 DISPLAY 'DENSE PASS' ELSE DISPLAY 'DENSE FAIL ' C.")
    o("STOP RUN.")
    for (i = 0; i < 10; i++) {
        print "       Q" i "."
        o("ADD 1 TO C.")
        if (i == 8) o("PERFORM Q9.")
    }
    print "       FILLER-P."
    for (i = 0; i < 2100; i++) o(sprintf("MOVE 'LITERAL %04d' TO T.", i % 700))
}
