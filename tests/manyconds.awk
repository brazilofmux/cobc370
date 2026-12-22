BEGIN {
    print "       IDENTIFICATION DIVISION."
    print "       PROGRAM-ID. MANYCOND."
    print "       DATA DIVISION."
    print "       WORKING-STORAGE SECTION."
    print "       01 AA PIC X."
    print "       01 BB PIC X."
    print "       PROCEDURE DIVISION."
    # Each compound IF has five condition nodes and only two operands.
    for (used = 0; used + 5 <= count; used += 5)
        print "           IF NOT (NOT (NOT (NOT (AA = BB)))) MOVE AA TO BB."
    for (; used < count; used++)
        print "           IF AA = BB MOVE AA TO BB."
    print "           STOP RUN."
}
