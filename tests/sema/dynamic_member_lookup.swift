// @dynamicMemberLookup: a member the type has not is the argument of its `subscript(dynamicMember:)`
struct Pet { var kind = "cat"; var age: Int = 3 }

@dynamicMemberLookup struct Named {
  subscript(dynamicMember name: String) -> Int { 1 }
}
@dynamicMemberLookup struct Settable {
  subscript(dynamicMember name: String) -> Int { get { 1 } set { } }
}
// a key path's subscript: the name is looked up on the key path's root
@dynamicMemberLookup struct Wrapper {
  var pet = Pet()
  subscript<T>(dynamicMember path: KeyPath<Pet, T>) -> T { pet[keyPath: path] }
}
// get-only, but of a writable key path (SwiftUI's Binding)
@dynamicMemberLookup struct Binding<Value> {
  var value: Value
  subscript<Subject>(dynamicMember path: WritableKeyPath<Value, Subject>) -> Binding<Subject> {
    Binding<Subject>(value: value[keyPath: path])
  }
}
@dynamicMemberLookup class Base {
  subscript(dynamicMember name: String) -> String { name }
}
class Derived: Base {}
@dynamicMemberLookup protocol Looked { subscript(dynamicMember name: String) -> Int { get } }
struct Impl: Looked { subscript(dynamicMember name: String) -> Int { 1 } }

func use(_ named: Named, _ settable: inout Settable, _ wrapper: Wrapper, _ binding: Binding<Pet>,
         _ derived: Derived, _ impl: Impl, _ optional: Base?) {
  let _: String = named.foo
  settable.bar = 3
  settable.baz += 1
  let _: String = settable.qux
  let _: String = wrapper.kind
  let _: String = wrapper.age
  let _: Binding<String> = binding.kind
  let _: String = binding.age
  let _: Int = derived.anything
  let _: Int = impl.anything
  let _: String? = optional?.anything
  let _: Int = wrapper.nosuch
  let _: Int = named.kind
  // a key path of a dynamic member
  let _: String = named[keyPath: \Named.foo]
  let _: String = wrapper[keyPath: \Wrapper.kind]
  let _: Int = wrapper[keyPath: \Wrapper.age]
  let _: String = settable[keyPath: \Settable.qux]
}
