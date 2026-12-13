func forwardPack<each T>(_ xs: repeat each T) -> (repeat each T) {
  return (repeat each xs)
}

let packed = forwardPack(1, "two", true)

@MainActor protocol MainProto {
  func step()
}

struct AdoptedMain: MainProto {
  func step() {}
  nonisolated func badFromNonisolated() {
    step()
  }
}

@preconcurrency @MainActor func legacyMainGlobal() {}
@MainActor func modernMainGlobal() {}

@MainActor final class LegacyMainOwner {
  @preconcurrency @MainActor func legacyRun() {}
  @MainActor func modernRun() {}
}

@preconcurrency @MainActor final class WholePreMainOwner {
  @MainActor func run() {}
}

func testPreconcurrencyCalls(_ a: LegacyMainOwner, _ b: WholePreMainOwner) {
  legacyMainGlobal()
  a.legacyRun()
  b.run()
  modernMainGlobal()
  a.modernRun()
}
