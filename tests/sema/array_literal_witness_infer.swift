// Associated type inference from witnesses whose requirement names `Self.<Assoc>` or uses a
// variadic parameter (`init(arrayLiteral elements: Self.ArrayLiteralElement...)`).
struct Bag: ExpressibleByArrayLiteral {
  init(arrayLiteral elements: String...) {}
}

func testBag() {
  let ok: Bag = ["a", "b"]
  let bad: Bag = [1]
  _ = (ok, bad)
}
