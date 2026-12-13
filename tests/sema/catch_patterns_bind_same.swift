// The patterns of one catch bind the same names, as a case's do; past them a name is the first
// pattern's (not reported unused where only that one is read).
enum E: Error { case a(Int), b(Int) }
func f() throws {}
func g() { do { try f() } catch E.a(let v), E.b(let w) { print(v, w) } catch {} }
func h() { do { try f() } catch E.a(let v), E.b(let v) { print(v) } catch {} }
