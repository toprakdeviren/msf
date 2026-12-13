// a method is no part of a key path (a dynamic member's too); a dynamic member of a writable key
// path's subscript has to set
struct P {
  var flag = false
  let fixed = 1
  var computed: Int { 1 }
  var settable: Int { get { 1 } set { } }
  func method() -> Int { 1 }
  func labeled(x: Int, _ y: Int) {}
  static func make() -> P { P() }
}
@dynamicMemberLookup struct Reader {
  subscript<T>(dynamicMember path: KeyPath<P, T>) -> T { P()[keyPath: path] }
}
@dynamicMemberLookup struct Writer {
  subscript<T>(dynamicMember path: WritableKeyPath<P, T>) -> T { get { P()[keyPath: path] } set { } }
}
func takeInt(_ path: KeyPath<P, Int>) {}
func use(_ reader: Reader, _ writer: inout Writer) {
  let _: Bool = reader.flag
  let _: Int = reader.fixed
  let _: Int = reader.settable
  let _ = reader.method
  let _: Int = reader.method()
  let _ = reader.labeled
  let _: Bool = writer.flag
  writer.flag = true
  writer.settable += 1
  let _: Int = writer.fixed
  let _: Int = writer.computed
  let _ = writer.method
  let _ = \P.method
  let _ = \P.labeled
  takeInt(\.method)
  _ = [P()].map(\.method)
  _ = [P()].map(\.flag)
}
