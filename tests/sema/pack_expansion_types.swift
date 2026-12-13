// A pack's tuple (`(repeat each T)`) is not one T: no member or conversion of T is held against it.
struct Box<each T> {
  var items: (repeat each T)
  func take(_ x: (repeat each T)) {}
  func probe(_ n: Int) -> Int {
    let w = items
    take(items)
    take(w)
    let m: Int = n + 1
    return m
  }
}
func pairs<each T, each U>(_ a: repeat each T, with b: repeat each U) -> (repeat (each T, each U)) {
  return (repeat (each a, each b))
}
func count<each T>(_ values: repeat each T) -> Int {
  var n = 0
  for _ in repeat each values { n += 1 }
  return n
}
