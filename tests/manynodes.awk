BEGIN {
    print "       IDENTIFICATION DIVISION."
    print "       PROGRAM-ID. MANYNODE."
    print "       DATA DIVISION."
    print "       WORKING-STORAGE SECTION."
    print "       01 AA PIC 99 VALUE 20."
    print "       01 BB PIC 99 VALUE 10."
    print "       01 CC PIC 999."
    print "       PROCEDURE DIVISION."
    # Six operands and five operators make eleven nodes per statement.
    for (used = 0; used + 11 <= count; used += 11)
        print "           COMPUTE CC = (AA + BB) + (AA + BB) + (AA + BB)."
    for (; used < count; used++)
        print "           COMPUTE CC = AA."
    print "           STOP RUN."
}
