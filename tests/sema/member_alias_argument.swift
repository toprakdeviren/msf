// A type alias among a type's members (`typealias Field = Outer.Style.Field`) in a generic
// argument (`Set<Field>`, `[Field]`) names what it names, as `Field` alone does
struct Outer { struct Style { enum Field: Hashable { case a }; init(one: Field) {}; init(set: Set<Field>) {}; init(arr: [Field]) {} } }
struct Wrap {
  typealias Field = Outer.Style.Field
  func a(_ f: Field) { _ = Outer.Style(one: f) }
  func b(_ f: Set<Field>) { _ = Outer.Style(set: f) }
  func c(_ f: [Field]) { _ = Outer.Style(arr: f) }
  func d(_ f: Field) { let s: Set<Field> = [f]; _ = Outer.Style(set: s) }
}
typealias TopField = Outer.Style.Field
func e(_ f: Set<TopField>) { _ = Outer.Style(set: f) }
