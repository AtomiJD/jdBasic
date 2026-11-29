# A notebook of jdBasic

Each `jdb` block below is a cell of code. Run the notebook in the browser:

```
jdbasic tools/cells_cli.jdb serve jdb/demos/jdlibs/cells_notes.md
```

Change the prices in the first block and run it: the blocks below that read
`prices` run again with it.

```jdb
DIM prices = [120, 80, 45, 300]
DIM vat = 0.19
```

The net sum, and the sum with VAT:

```jdb
DIM net = SUM(prices)
PRINT "net   "; net
PRINT "gross "; ROUND(net * (1 + vat), 2)
```
```output
net   545
gross 648.55
```

The prices from the largest down, and how far each is from the mean:

```jdb
DIM ranked = SORT(prices, TRUE)
FOR EACH p IN ranked
    PRINT p, ROUND(p - MEAN(prices), 1)
NEXT
```
```output
300 163.8
120 -16.3
80 -56.3
45 -91.3
```

A FUNC one block defines is called by the next:

```jdb
FUNC WithVat(amount)
    RETURN ROUND(amount * (1 + vat), 2)
ENDFUNC
```

```jdb
PRINT SELECT(LAMBDA a -> WithVat(a), prices)
```
```output
[142.8, 95.2, 53.55, 357]
```
