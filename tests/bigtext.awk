# A page of working storage leaves two bases for shared constants.
# 240 distinct padded literals would need 9600 bytes there.
BEGIN {
    print "       IDENTIFICATION DIVISION."
    print "       PROGRAM-ID. BIGTEXT."
    print "       DATA DIVISION."
    print "       WORKING-STORAGE SECTION."
    print "       01 FILLER PIC X(4096)."
    print "       01 TEXT-FIELD PIC X(40)."
    print "       PROCEDURE DIVISION."
    for (i = 0; i < 2048; i++)
        printf "           MOVE \"ITEM-%04d\" TO TEXT-FIELD.\n", i % 240
    print "           STOP RUN."
}
