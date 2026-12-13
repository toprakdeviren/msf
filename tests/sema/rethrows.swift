// rethrows: call passing a throwing closure requires try (including trailing closures)
func t() throws -> Int { 1 }
func r(_ g: () throws -> Int) rethrows -> Int { try g() }
func s(_ x: Int, _ g: () throws -> Int) rethrows -> Int { try g() }
func f10() { _ = r { 1 } }
func f11() throws { _ = r { try t() } }
func f12() { _ = r { try t() } }
func f13() throws { _ = try r { try t() } }
func f14() { do { _ = r { try t() } } catch {} }
func f15() { _ = r { (try? t()) ?? 0 } }
func f16() throws { _ = s(try t()) { 1 } }
func f17() throws { _ = r { do { return try t() } catch { return 0 } } }
