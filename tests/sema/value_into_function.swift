// a value where a function is expected: a sure mismatch (`run(5)` of `run(_: () -> Int)`)
func run(_ f: () -> Int) {}
func t(x: Int) {
  run(5)
  run(x)
  run({ 1 })
}
