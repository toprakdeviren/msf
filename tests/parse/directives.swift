// What swiftc reads its own way, not as expressions or macros

// the language's attributes: @available as #available, @objc a compound name, others tokens
@available(*, deprecated, renamed: "other")
@_semantics("array.count")
@objc(run:with:)
func run() {}

// a user's attribute has a call's arguments
@Wrapper("value", limit: 3) var wrapped = 0

// #keyPath is a key path, not a macro; \ key paths
let a = #keyPath(UIApplication.shared)
let b = list.map(\.peer.id)

// diagnostics and the line table: not macros
#warning("not yet")
#sourceLocation(file: "a.swift", line: 10)
#sourceLocation()

// `discard self` is a statement, `discard(x)` a call
func finish() {
    discard(result)
    discard self
}
