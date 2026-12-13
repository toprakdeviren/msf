protocol P { associatedtype Output; var out: Output { get } }
struct C<L: P> where L.Output == Bool {
  func f(_ l: L) -> Int { l.out } }
func g<M: P>(_ m: M) -> Int where M.Output == String { m.out }
