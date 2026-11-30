# Repros of tickets closed against epic #1261

These are the smallest repro programs of the open jdTrakr bug tickets closed on 2026-11-30 against epic #1261 (-c on one value model: VARIANT and counting by rule, design in doc/design/variant_native_plan.md). Class A is the inference of untyped values in the compiled backend and becomes a test of stage #1266 (VARIANT compiled as the VM Value); class B is ownership and counting and becomes a test of stage #1267 (counting by rule). Each program is copied verbatim from its ticket; the expected output is the interpreter's answer as the ticket states it. The programs are to be turned into stage tests that run on both backends and under JDB_RC_POISON=1.

## #1074 - -c refuses `n = F(...)` for a FUNC whose result `DIM n AS INTEGER = F(...)` accepts (tests/regression/test_native_vm_args.jdb does not compile)

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
FUNC Record(rec, acc)
    acc{rec{"user"}} = rec{"score"}
    RETURN MAP.SIZE(acc)
ENDFUNC
DIM accepted = {}
DIM n AS INTEGER = Record(JSON.PARSE("{""user"": ""ada"", ""score"": 90}"), accepted)
n = Record(JSON.PARSE("{""user"": ""bob"", ""score"": 89.5}"), accepted)
PRINT n
```

Expected (interpreter):

```
2
```

## #1117 - -c: a map from a builtin put straight into an array literal cannot be read back

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
DIM a AS ARRAY = [FILE.STAT("some_file")]
PRINT TYPEOF(a[0])      ' OBJECT
PRINT a[0]{"size"}      ' Unhandled exception: Cannot index into -nan
```

## #1124 - Compiled, a cell of a VM array handed to an AS INTEGER parameter arrives as the wrong number

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
FUNC Twice(n AS INTEGER) AS INTEGER
    RETURN n * 2
ENDFUNC
DIM m = JSON.PARSE("[21, 22]")
PRINT Twice(m[0])      ' interpreter 42, native 14
```

Expected (interpreter):

```
42
```

## #1153 - Compiled, TYPEOF of a whole-number cell answers FLOAT64 where the interpreter answers INT64: DYNAMIC arrays, arrays with mixed cells, `DIM n[2] AS INTEGER`

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
DIM d AS DYNAMIC = ["a", 2, 3.5, TRUE]
PRINT TYPEOF(d[0]); " "; TYPEOF(d[1]); " "; TYPEOF(d[2]); " "; TYPEOF(d[3])
DIM na AS ARRAY = [1, 2, 3]
na[1] = "two"
PRINT TYPEOF(na[0]); " "; TYPEOF(na[1])
DIM n[2] AS INTEGER
PRINT TYPEOF(n[0])
DIM dd[2] AS DOUBLE
dd[0] = 3
PRINT TYPEOF(dd[0])
```

Expected (interpreter):

```
STRING INT64 FLOAT64 BOOLEAN
INT64 STRING
INT64
INT64
```

## #1170 - Compiled, an untyped `DIM r = s[0]` of a row of a STACK result or of `matrix + 0` makes a number: PRINT r prints 0, SUM answers 0, TYPEOF answers FLOAT64

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
DIM s AS ARRAY = STACK(1, [10, 20, 30], [100, 200, 300])
DIM r = s[0]
PRINT "untyped: "; r
PRINT "len: "; LEN(r)
PRINT "sum: "; SUM(r)
PRINT "cell: "; r[1]
PRINT "kind: "; TYPEOF(r)
DIM q AS ARRAY = s[0]
PRINT "typed: "; q
DIM B AS ARRAY = [[1, 2], [3, 4]] + 0
DIM r3 = B[1]
PRINT "arith: "; r3
```

Expected (interpreter):

```
untyped: [10, 100]
len: 2
sum: 110
cell: 100
kind: ARRAY
typed: [10, 100]
arith: [3, 4]
```

## #1171 - Compiled, a text added to an array that sits in a cell (STACK row, cell of a mixed array) gives one text `row: [10, 100]`; the interpreter and a known array give `[row: 10, row: 100]`

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
DIM v AS ARRAY = [10, 100]
DIM s AS ARRAY = STACK(1, [10, 20, 30], [100, 200, 300])
DIM mixed AS ARRAY = [[1, 2], "x"]
PRINT "known: " + v
PRINT "row: " + s[0]
PRINT "cell: " + mixed[0]
PRINT LEN("n=" + v); " "; LEN("n=" + s[0]); " "; LEN("n=" + mixed[0])
```

Expected (interpreter):

```
[known: 10, known: 100]
[row: 10, row: 100]
[cell: 1, cell: 2]
2 2 2
```

## #1172 - Compiled, FORMAT$("{}", s[0]) of a row of a STACK result prints 0; the interpreter prints `[10, 100]`

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
DIM v AS ARRAY = [10, 100]
DIM s AS ARRAY = STACK(1, [10, 20, 30], [100, 200, 300])
DIM mixed AS ARRAY = [[1, 2], "x"]
DIM mp AS MAP = {"flat": [9, 10]}
PRINT "known: "; FORMAT$("{}", v)
PRINT "row: "; FORMAT$("{}", s[0])
PRINT "cell: "; FORMAT$("{}", mixed[0])
PRINT "map: "; FORMAT$("{}", mp{"flat"})
PRINT "text cell: "; FORMAT$("{}", mixed[1])
```

Expected (interpreter):

```
known: [10, 100]
row: [10, 100]
cell: [1, 2]
map: [9, 10]
text cell: x
```

## #1186 - Compiled, a function reference read from an array cell and handed to a FUNC that calls it (`CallCell(fns[1], 5)`) ends in a segmentation fault

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
FUNC One(x)
    RETURN x + 1
ENDFUNC
FUNC CallCell(f, v)
    RETURN f(v) * 2
ENDFUNC
DIM fns = [One@, One@]
DIM k = fns[1]
PRINT "cell to variable: "; k(5)
PRINT "array cell: "; CallCell(fns[1], 5)
PRINT "done"
```

Expected (interpreter):

```
cell to variable: 6
array cell: 12
done
```

## #1189 - Compiled, a FUNC that reaches ENDFUNC without RETURN, or whose only RETURN is `RETURN NONE`, answers a number: TYPEOF says FLOAT64, the stored result prints 0 and ISNONE is FALSE

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
FUNC Nothing()
    RETURN NONE
ENDFUNC
PRINT TYPEOF(Nothing())
DIM r = Nothing()
PRINT TYPEOF(r); " "; ISNONE(r); " "; r
```

Expected (interpreter):

```
NONE
NONE TRUE NONE
```

## #1191 - Compiled, a FUNC with an untyped parameter that answers `"<" + a` for an array prints garbage bytes; `a + "!"` answers one text `[p, q]!` instead of `[p!, q!]`

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
FUNC Tag(a)
    RETURN a + "!"
ENDFUNC
FUNC Lead(a)
    RETURN "<" + a
ENDFUNC
FUNC TagTyped(a AS ARRAY) AS ARRAY
    RETURN a + "!"
ENDFUNC
DIM sa AS ARRAY = ["p", "q"]
DIM na AS ARRAY = [1, 2]
PRINT "typed: "; TagTyped(sa)
PRINT "len: "; LEN(Tag(sa))
PRINT "text arg: "; Tag("p")
PRINT "tag: "; Tag(sa)
PRINT "lead: "; Lead(sa)
PRINT "numbers: "; Tag(na)
```

Expected (interpreter):

```
typed: [p!, q!]
len: 2
text arg: p!
tag: [p!, q!]
lead: [<p, <q]
numbers: [1!, 2!]
```

## #1220 - Compiled, a FUNC that RETURNs the answer of EVAL or REGEX.MATCH answers 0

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
FUNC Rows()
    DIM r = EVAL("[[1, 2], [3, 4]]")
    RETURN r
ENDFUNC
FUNC Direct()
    RETURN EVAL("[1, 2, 3]")
ENDFUNC
FUNC Parts(t$)
    RETURN REGEX.MATCH("(\d+)-(\d+)", t$)
ENDFUNC
PRINT Rows()
PRINT Direct()
PRINT Parts("10-20")
```

Expected (interpreter):

```
[[1, 2], [3, 4]]
[1, 2, 3]
[10, 20]
```

## #1235 - Compiled, a missing map key joined to a text gives `0` (`"[" + m{"title"} + "]"` prints `[0]`); the interpreter prints `[NONE]`

Fixed on both backends by #1270 (NONE joins as an empty text); kept as a check.

```basic
OPTION "EXPLICIT"
DIM m AS MAP = {"name": "bo"}
PRINT "[" + m{"title"} + "]"
DIM s AS STRING = m{"title"} + m{"name"}
PRINT s
PRINT m{"title"} + "x"
PRINT m{"title"}
```

Expected (both backends):

```
[]
bo
x
NONE
```

## #1239 - Compiled, a TYPE method without a return type that returns an array answers 0

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
TYPE S
    FUNC Lit()
        RETURN [8, 9]
    ENDFUNC
    FUNC Word()
        RETURN "w"
    ENDFUNC
ENDTYPE
DIM o AS S
PRINT o.Lit()
PRINT o.Word()
```

Expected (interpreter):

```
[8, 9]
w
```

## #1242 - Compiled, APPEND of a date to an array stores a plain number: TYPEOF of the cell is FLOAT64 and PRINT shows the seconds

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
DIM d AS DATE = CVDATE("2026-03-01")
DIM ap AS ARRAY = []
ap = APPEND(ap, d)
PRINT TYPEOF(ap[0]); " "; ap[0]
PRINT ap
```

Expected (interpreter):

```
DATE 2026-03-01 00:00:00
[2026-03-01 00:00:00]
```

## #1243 - Compiled, a number added to a date that was read from a map into an untyped variable answers a plain number

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
DIM d AS DATE = CVDATE("2026-03-01")
DIM m AS MAP = {"k": d}
DIM v = m{"k"}
PRINT TYPEOF(v); " "; v
DIM l = v + 86400
PRINT TYPEOF(l); " "; l
PRINT m{"k"} + 86400
```

Expected (interpreter):

```
DATE 2026-03-01 00:00:00
DATE 2026-03-02 00:00:00
2026-03-02 00:00:00
```

## #1252 - Compiled, a FUNC that calls a main-program variable holding a function reference (`DIM op = Plus1@`) ends in "Undefined function: <garbage>"

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
FUNC Plus1(v)
    RETURN v + 1
ENDFUNC
DIM op = Plus1@
FUNC OnlyCall()
    RETURN op(30)
ENDFUNC
PRINT OnlyCall()
```

Expected (interpreter):

```
31
```

## #1257 - Compiled, a TYPE method without a return type answers 1 for TRUE, seconds for a date and 0 where it ends without a value

Class A (inference of an untyped value), test of stage #1266.

```basic
OPTION "EXPLICIT"
TYPE S
    FUNC Flag()
        DIM n AS INTEGER = 1
        RETURN n > 0
    ENDFUNC
    FUNC When()
        RETURN CVDATE("2026-03-01")
    ENDFUNC
    FUNC Nothing2()
    ENDFUNC
ENDTYPE
DIM o AS S
PRINT o.Flag()
PRINT o.When()
PRINT o.Nothing2()
```

Expected (interpreter):

```
TRUE
2026-03-01 00:00:00
NONE
```

## #1110 - Compiled, IIF texts stay behind in variables that are not sole owners and in passed-on answers

Class B (ownership and counting), test of stage #1267.

Fragments from the ticket (forms that leak), no full program:

- `glob = IIF(cfg{"flags"}, "q" + STR$(i), 0)` where `glob` is written elsewhere (leak pattern `iiftext`, listed in `tests/leak/known_leaks.txt`)
- `SORT(IIF(...))`, `JOIN(IIF(...), ",")`, `FirstCell(IIF(...))`, `IIF(...)[0]`, `FOR EACH x IN IIF(...)`
- `FirstCell(Label(signs))` where Label returns an IIF

Expected: the heap stays flat over 20000 calls (SYS.HEAP), with no value freed early under JDB_RC_POISON=1.

## #1111 - Compiled, an array condition built for IIF (literal or comparison) leaks

Class B (ownership and counting), test of stage #1267.

Fragment from the ticket:

```basic
SUB Run(calls AS INTEGER)
    DIM i AS INTEGER
    DIM answer = []
    FOR i = 1 TO calls
        answer = IIF([1, 0, 1], 1, 2)
    NEXT
ENDSUB
```

Expected: the heap stays flat over 20000 calls (SYS.HEAP), with no value freed early under JDB_RC_POISON=1.

## #1112 - Compiled, containers DIMmed inside a FUNC that returns an IIF over them leak

Class B (ownership and counting), test of stage #1267.

Fragment from the ticket:

```basic
FUNC GridLocal()
    DIM localGrid = [[1, 0], [0, 1]]
    RETURN IIF(localGrid, "on", "off")
ENDFUNC
FUNC FlatFromLocalMap()
    DIM localFlags = [1, 0, 1]
    DIM localNames = {"yes": "y", "no": "n"}
    RETURN IIF(localFlags, localNames{"yes"}, localNames{"no"})
ENDFUNC
```

Expected: the heap stays flat over 20000 calls (SYS.HEAP), with no value freed early under JDB_RC_POISON=1.
