// Pack expansion shape requirements: body-level and call-site checks.
func pairs<each A, each B>(_ left: repeat each A, with right: repeat each B) -> (repeat (each A, each B)) {
  (repeat (each left, each right))
}
func badZip<each A, each B>(_ left: repeat each A, with right: repeat each B) {
  _ = (repeat (each left, each right))
}
func samePack<each A>(_ left: repeat each A, with right: repeat each A) -> (repeat (each A, each A)) {
  (repeat (each left, each right))
}
let ok1 = pairs(1, "two", with: true, 3.0)
let bad1 = pairs(1, "two", with: true)
let bad2 = samePack(1, "two", with: 3)
