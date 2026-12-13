enum E: Error { case x }
func f() throws(E) -> Int { throw .x }
func g<T, Err: Error>(_ body: () throws(Err) -> T) throws(Err) -> T { try body() }
func h() throws(E) -> Int { try g { try f() } }
func k() throws(E) -> Int { try g { () throws(E) in try f() } }
func m() throws(E) -> Int { try g { 1 } }
func n() throws -> Int { try g { try f() } }
func u() throws(E) -> Int { try g { do { return try f() } catch { return 0 } } }
