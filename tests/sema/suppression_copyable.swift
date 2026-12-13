// A struct or enum that is Copyable cannot hold a value of a parameter that `~Copyable` takes
// Copyable from (`T: ~Copyable`, `where T: ~Copyable`), alone or optional
struct A<T: ~Copyable> { var a: T }
struct B<T: ~Copyable> { var a: T?; var b: Int }
enum C<T: ~Copyable> { case a(T), b }
enum D<T: ~Copyable> { case a(Int, T?), b }
struct E<T> where T: ~Copyable { var a: T }
struct F<T: ~Copyable & Equatable> { var a: T }
struct G<T: ~Copyable, U: ~Copyable> { var a: U; var b: T }
struct H<T: ~Copyable>: Equatable { var a: T }
