// a closure's capture list with no ]: an array to swiftc; a , left out on the line in a collection
func t() {
  f(using: { [weak self _ in
    print(1)
  })
  g { [weak self, unowned x y in print(2) }
  h { [weak self in print(3) }
}
let ok = [String: any Sendable]()
let ok2 = [(Int) -> Int]()
