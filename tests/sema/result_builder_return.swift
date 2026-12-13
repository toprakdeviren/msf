// A @resultBuilder function whose built body type does not convert to its declared return type
// reports convert_return at the body block.
@resultBuilder
struct IntBuilder {
  static func buildBlock(_ x: Int) -> Int { x }
}

@IntBuilder func ok() -> Int { 1 }
@IntBuilder func bad() -> String { 1 }
