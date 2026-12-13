// the other file: its members, extensions and functions are module_a.swift's
extension Box: Sized, Named {
  var size: Int { count + shared() }
  var name: String { "box" }
}
extension Crate {
  func twice() -> Int { count * 2 + size }
  func text() -> String { label() }
}
