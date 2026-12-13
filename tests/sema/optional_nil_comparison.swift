// `v == nil` and `Optional(v) == nil` are no error where the wrapped type is no Equatable (a type
// parameter nothing constrains, an existential): the `nil` is the comparison type's, not an
// optional of the wrapped type. A type parameter with two constraints meets both.
protocol Rep {}
protocol Named {}
struct Both: Rep, Named {}
func plain<T>(_ v: T?) -> Bool { v == nil }
func plain_not<T>(_ v: T?) -> Bool { nil != v }
func hashed<T: Hashable>(_ v: T?) -> Bool { v == nil }
func exist(_ v: any Rep) -> Bool { Optional(v) == nil }
func twice<T>(_ a: T) where T: Rep, T: Named {}
func use<T: Rep & Named>(_ t: T, _ b: Both, _ e: any Rep & Named) {
  twice(t)
  twice(b)
  twice(e)
}
