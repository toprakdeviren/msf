enum E: Error { case x }
enum E2: Error { case y }
func f2() throws(E2) -> Int { throw .y }
func b() throws(E) -> Int { try f2() }
func u() throws -> Int { 1 }
func c() throws(E) -> Int { try u() }
func n() throws(Never) -> Int { 1 }
func d() throws(E) -> Int { try n() }
func g() throws(E) -> Int { do { return try u() } catch { throw .x } }
