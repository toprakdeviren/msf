// a rethrows call throws by a closure given to it itself, not one given to another call in it
func f(_ b: () throws -> Void) rethrows { try b() }
func h(_ b: () throws -> Void) { }
func t() throws {}
func g() {
  f { try t() }
  f { h { try t() } }
  f { (try? t()) ?? () }
}
