// Access across the files of a module: b.swift uses what this file keeps to itself.
private func hidden() {}
fileprivate let secret = 1
func visible() {}

struct Box {
  private var inner = 0
  fileprivate func peek() {}
  private(set) var count = 0
  func open() {}
}
