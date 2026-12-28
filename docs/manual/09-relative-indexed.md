# Relative and indexed files

An **indexed** file keeps its records in the order of a key inside each
record, and finds a record by its key.  A **relative** file keeps its
records in numbered slots, and finds a record by its number.  Either may
be read in order, read or written at any record, or both.  This chapter
covers how such files are declared and set up on MVS, and the
statements that use them.

## On MVS

| Organization | System-name | The data set |
|---|---|---|
| INDEXED | `ddname`, or `AS-ddname` | a VSAM key-sequenced data set (KSDS) |
| INDEXED | `DA-I-ddname` | an ISAM data set, in IKFCBL00's dialect (below) |
| RELATIVE | `ddname`, or `AS-ddname` | a VSAM relative-record data set (RRDS) |

A VSAM cluster is defined with IDCAMS before a program uses it.  Its
record size and key must match the program's record and RECORD KEY.
The examples in this chapter run on these two clusters:

```
  DEFINE CLUSTER (NAME(VSTEST.MANUAL.KSDS) INDEXED KEYS(5 0) -
    RECORDSIZE(40 40) VOLUMES(WORK01) TRACKS(2 1) -
    SHAREOPTIONS(3 3) REUSE) -
    DATA (NAME(VSTEST.MANUAL.KSDS.DATA)) -
    INDEX (NAME(VSTEST.MANUAL.KSDS.INDEX))
  DEFINE CLUSTER (NAME(VSTEST.MANUAL.RRDS) NUMBERED -
    RECORDSIZE(40 40) VOLUMES(WORK01) TRACKS(2 1) -
    SHAREOPTIONS(3 3) REUSE) -
    DATA (NAME(VSTEST.MANUAL.RRDS.DATA))
```

`KEYS(5 0)` is a key 5 bytes long at offset 0.  REUSE lets OPEN
OUTPUT empty the cluster and load it again, so a program that creates
the file can be run more than once.  Without REUSE, a cluster can be
loaded only while it is empty.  The DD statement names the cluster:

```
//KSDS     DD DSN=VSTEST.MANUAL.KSDS,DISP=OLD
```

IKFCBL00 cannot use VSAM at all, so everything in this chapter but the
ISAM section is beyond it.

## The SELECT entry

```
SELECT file-name ASSIGN TO system-name
    ORGANIZATION IS {INDEXED | RELATIVE}
    [ACCESS MODE IS {SEQUENTIAL | RANDOM | DYNAMIC}]
    [RECORD KEY IS data-name-1]
    [ALTERNATE RECORD KEY IS data-name-2 [WITH DUPLICATES]] ...
    [RELATIVE KEY IS data-name-3]
    [FILE STATUS IS data-name-4].
```

- **ACCESS MODE** says how the program reaches records.  SEQUENTIAL,
  the default, is in key or number order.  RANDOM is by key or number,
  one record at a time.  DYNAMIC is both: READ NEXT goes in order, and
  READ and WRITE go by key.
- **RECORD KEY**, for an indexed file, names the key: an alphanumeric
  item in the record, at the place and of the length the cluster's KEYS
  gives.  Every record's key is different.
- **ALTERNATE RECORD KEY** names another key in the record, through
  which the file can also be read.  WITH DUPLICATES lets records share
  its values.  Up to four alternate keys are allowed.
- **RELATIVE KEY**, for a relative file, names an unsigned integer item
  outside the record.  It holds the record number that a random READ or
  WRITE uses, and that a sequential READ sets.  Sequential access needs
  it only for START.

## The statements

| Statement | Sequential access | Random access | Dynamic access |
|---|---|---|---|
| `READ f [NEXT]` | the next record | -- | `READ f NEXT`: the next record |
| `READ f [KEY IS k]` | -- | the record with the key, or number | the same |
| `WRITE r` | the next record, keys ascending | at its key or number | at its key or number |
| `REWRITE r` | the record last READ | the record with the key | the record with the key |
| `DELETE f` | the record last READ | the record with the key | the record with the key |
| `START f` | positions for READ | -- | positions for READ NEXT |

**OPEN** works as for sequential files.  OUTPUT creates the file,
emptying a REUSE cluster first.  I-O allows READ, WRITE, REWRITE and
DELETE.  EXTEND is for sequential files only in the 1974 standard.  A
cluster that has never held a record opens INPUT or I-O as a file with
no records: a sequential READ is AT END, and a READ by key or a START is
INVALID KEY, status 23.

An indexed file opened OUTPUT with ACCESS RANDOM or DYNAMIC takes its
records in any order.  VSAM loads in key order only, so ascending keys
are still the faster way.

**READ** in sequential order takes `AT END`, and READ by key takes
`INVALID KEY`.  Dynamic access uses READ NEXT for the first and READ
for the second.  **KEY IS** names the RECORD KEY or an alternate key.
The READ is by that key's value, and later READ NEXTs follow it.  For a
relative file, a sequential READ sets the RELATIVE KEY to the number
of the record it read, and skips empty slots.

**WRITE, REWRITE and DELETE** take `INVALID KEY` for a key that is not
allowed or not there: a duplicate key, a key out of ascending order in
sequential access, a key that REWRITE would change, or no such record.
A REWRITE or DELETE in sequential access acts on the record that the
last READ returned.  With dynamic access, a WRITE, REWRITE or DELETE by
key does not move the file's position: the next READ NEXT goes on from
the last READ or START.  After an OPEN or a START, that is the record
found then, even if one is written before it in the meantime.

```
START file-name [KEY IS {EQUAL TO | = | GREATER THAN | >
                        | NOT LESS THAN | NOT <} data-name]
    [INVALID KEY statement ...]
```

**START** positions the file without reading.  The next READ NEXT, or
the next READ in sequential access, gets the first record whose key
meets the condition against the value now in data-name.  Data-name is
the RECORD KEY, an alternate key, or the RELATIVE KEY.  Without KEY IS,
it is EQUAL TO the RECORD KEY.  If no record meets it, the INVALID KEY
statements run.  In an indexed file data-name may also be an alphanumeric
item or a group that is the first part of a key, such as the department
at the front of an employee number.  The keys are then compared over that
part only: EQUAL TO finds the first record of the group, and GREATER THAN
the first record past it.  `>=` and `GREATER THAN OR EQUAL TO` are COBOL-85.

## File status

| Status | Meaning |
|---|---|
| `00` | the statement succeeded |
| `02` | succeeded, and the record read or written has an alternate key value another record also has |
| `10` | READ found the end of the file |
| `21` | a key out of sequence: a sequential WRITE not in ascending order, or a REWRITE that would change the key |
| `22` | WRITE of a key that is already there |
| `23` | no record with the key or number |
| `24` | the cluster is full |
| `30` | any other error, including an OPEN that could not be done |

A statement that fails runs its INVALID KEY or AT END statements, or,
without them, the file's USE procedure (chapter 8).

## An indexed file

The program below loads the cluster in key order, reads it by key, then
changes it with dynamic access.

```{.cobol .body .compile .run dd="KSDS DSN=VSTEST.MANUAL.KSDS,DISP=OLD"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT PARTS ASSIGN TO KSDS
               ORGANIZATION IS INDEXED
               ACCESS MODE IS DYNAMIC
               RECORD KEY IS PART-NO
               FILE STATUS IS PARTS-STATUS.
       DATA DIVISION.
       FILE SECTION.
       FD  PARTS.
       01  PART-RECORD.
           05  PART-NO         PIC X(5).
           05  PART-NAME       PIC X(20).
           05  ON-HAND         PIC 9(5).
           05  FILLER          PIC X(10).
       WORKING-STORAGE SECTION.
       01  PARTS-STATUS        PIC XX.
       PROCEDURE DIVISION.
           OPEN OUTPUT PARTS.
           MOVE SPACES TO PART-RECORD.
           MOVE 'A1000' TO PART-NO.
           MOVE 'BOLT' TO PART-NAME.
           MOVE 500 TO ON-HAND.
           WRITE PART-RECORD.
           MOVE 'B2000' TO PART-NO.
           MOVE 'NUT' TO PART-NAME.
           MOVE 750 TO ON-HAND.
           WRITE PART-RECORD.
           MOVE 'C3000' TO PART-NO.
           MOVE 'WASHER' TO PART-NAME.
           MOVE 20 TO ON-HAND.
           WRITE PART-RECORD.
           CLOSE PARTS.
           OPEN I-O PARTS.
           MOVE 'B2000' TO PART-NO.
           READ PARTS INVALID KEY DISPLAY 'NO B2000'.
           DISPLAY 'READ ' PART-NO ' ' PART-NAME ON-HAND.
           ADD 100 TO ON-HAND.
           REWRITE PART-RECORD INVALID KEY DISPLAY 'NOT REWRITTEN'.
           MOVE 'B1500' TO PART-NO.
           READ PARTS INVALID KEY DISPLAY 'NO B1500, STATUS '
                                          PARTS-STATUS.
           MOVE 'A1000' TO PART-NO.
           WRITE PART-RECORD INVALID KEY DISPLAY 'A1000 ALREADY THERE'
                                         ', STATUS ' PARTS-STATUS.
           MOVE 'C3000' TO PART-NO.
           DELETE PARTS INVALID KEY DISPLAY 'NO C3000'.
           MOVE 'A1000' TO PART-NO.
           START PARTS KEY IS GREATER THAN PART-NO
               INVALID KEY DISPLAY 'NOTHING AFTER A1000'.
           READ PARTS NEXT AT END DISPLAY 'END'.
           DISPLAY 'NEXT ' PART-NO ' ' PART-NAME ON-HAND.
           READ PARTS NEXT AT END DISPLAY 'END, STATUS ' PARTS-STATUS.
           CLOSE PARTS.
           STOP RUN.
```

```{.output}
READ B2000 NUT                 00750
NO B1500, STATUS 23
A1000 ALREADY THERE, STATUS 22
NEXT B2000 NUT                 00850
END, STATUS 10
```

## A relative file

Records are written at the numbers the RELATIVE KEY gives.  A
sequential READ passes over the empty slots and sets the RELATIVE KEY
to the number of each record it finds.

```{.cobol .body .compile .run dd="RRDS DSN=VSTEST.MANUAL.RRDS,DISP=OLD"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT SLOTS ASSIGN TO RRDS
               ORGANIZATION IS RELATIVE
               ACCESS MODE IS DYNAMIC
               RELATIVE KEY IS SLOT-NO
               FILE STATUS IS SLOT-STATUS.
       DATA DIVISION.
       FILE SECTION.
       FD  SLOTS.
       01  SLOT-RECORD         PIC X(40).
       WORKING-STORAGE SECTION.
       01  SLOT-NO             PIC 9(4).
       01  SLOT-STATUS         PIC XX.
       PROCEDURE DIVISION.
           OPEN OUTPUT SLOTS.
           MOVE 2 TO SLOT-NO.
           MOVE 'IN SLOT TWO' TO SLOT-RECORD.
           WRITE SLOT-RECORD INVALID KEY DISPLAY 'NOT WRITTEN'.
           MOVE 5 TO SLOT-NO.
           MOVE 'IN SLOT FIVE' TO SLOT-RECORD.
           WRITE SLOT-RECORD INVALID KEY DISPLAY 'NOT WRITTEN'.
           CLOSE SLOTS.
           OPEN INPUT SLOTS.
           MOVE 3 TO SLOT-NO.
           READ SLOTS INVALID KEY DISPLAY 'SLOT 3 IS EMPTY, STATUS '
                                          SLOT-STATUS.
           MOVE 1 TO SLOT-NO.
           START SLOTS KEY IS NOT LESS THAN SLOT-NO.
           READ SLOTS NEXT AT END DISPLAY 'END'.
           DISPLAY SLOT-NO ' ' SLOT-RECORD.
           READ SLOTS NEXT AT END DISPLAY 'END'.
           DISPLAY SLOT-NO ' ' SLOT-RECORD.
           READ SLOTS NEXT AT END DISPLAY 'END, STATUS ' SLOT-STATUS.
           CLOSE SLOTS.
           STOP RUN.
```

```{.output}
SLOT 3 IS EMPTY, STATUS 23
0002 IN SLOT TWO
0005 IN SLOT FIVE
END, STATUS 10
```

## Alternate keys

An alternate key is a VSAM alternate index over the cluster, with a
path to it.  The program names the key in the record, and COBC370
reaches the path through a DD statement of its own.  The path's ddname
is the base cluster's ddname cut to five characters, followed by `01`
for the first alternate key, `02` for the second, and so on, which is
IBM's convention:

```
           SELECT EMPLOYEES ASSIGN TO EMPFILE
               ORGANIZATION IS INDEXED
               ACCESS MODE IS DYNAMIC
               RECORD KEY IS EMP-NO
               ALTERNATE RECORD KEY IS EMP-DEPT WITH DUPLICATES
               FILE STATUS IS EMP-STATUS.
...
           MOVE 'SALES' TO EMP-DEPT.
           READ EMPLOYEES KEY IS EMP-DEPT
               INVALID KEY DISPLAY 'NO ONE IN SALES'.
```

```
//EMPFILE  DD DSN=...the base cluster...,DISP=OLD
//EMPFI01  DD DSN=...the path over EMP-DEPT's index...,DISP=OLD
```

The alternate index is defined with UPGRADE, so VSAM keeps it up to
date as the base changes.  It is built with BLDINDEX after the base is
loaded, because VSAM does not maintain an index while the base is being
created.  READ ... KEY IS and START ... KEY IS make the alternate key
the key of reference, and READ NEXT then goes in its order.  A file the
program opens I-O cannot be read by an alternate key: VSAM will not
open a path over a base that is open for update in another way.  A file
with alternate keys is loaded in ascending order of its RECORD KEY,
whatever its access mode, and must hold a record before it is opened
I-O.

## ISAM

COBC370 also reads and writes ISAM data sets, in the dialect of
IKFCBL00, which has no VSAM.  The system-name is `DA-I-ddname`.  A
file that COBC370 creates is written with ISAM's delete option, which
uses the record's first byte to mark deleted records, so its record
begins with a `PIC X` and the RECORD KEY comes after it; COBC370
refuses an OPEN OUTPUT whose key starts in the first byte.  Random access names
the record wanted by a **NOMINAL KEY**, an item in WORKING-STORAGE:

```
           SELECT ACCOUNTS ASSIGN TO DA-I-ACCTS
               ACCESS MODE IS RANDOM
               RECORD KEY IS ACCT-KEY
               NOMINAL KEY IS WANTED-ACCT.
...
       01  ACCT-RECORD.
           05  ACCT-DELETE     PIC X.
           05  ACCT-KEY        PIC X(6).
...
           MOVE '100200' TO WANTED-ACCT.
           READ ACCOUNTS INVALID KEY DISPLAY 'NO SUCH ACCOUNT'.
```

An ISAM file can be created with OPEN OUTPUT in sequential access, read
in sequential or random access, and added to in random access with
WRITE.  `APPLY CYL-OVERFLOW OF n TRACKS ON file` (section 3.4) gives
the file an overflow area for records added later.  OPEN I-O,
OPEN EXTEND, REWRITE, DELETE and START are not implemented for ISAM.
