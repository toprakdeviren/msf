// A member type alias read without the lookups (a setter's `newValue` of a `Set<Field>`
// property) is the same type as read with them (`_allowed: Set<Field>`)
struct Outer { struct Style { struct Field: Hashable {}; var fields: Set<Field> } }
struct Wrap {
  typealias Field = Outer.Style.Field
  var _allowed: Set<Field>
  var allowed: Set<Field> {
    get { return _allowed }
    set { _allowed = newValue }
  }
  var inner: Outer.Style
  var other: Set<Field> {
    get { inner.fields }
    set { inner.fields = newValue }
  }
}
