// A generic type that suppresses Copyable too, or holds no value of a suppressed parameter
struct A<T: ~Copyable>: ~Copyable { var a: T }
struct B<T: ~Copyable>: ~Copyable { var a: T?; var b: Int }
enum C<T: ~Copyable>: ~Copyable { case a(T), b }
struct D<T> { var a: T; var b: T? }
struct E<T: ~Copyable> { var a: Int; var f: () -> Int; var m: T.Type? }
struct F<T>: ~Copyable where T: ~Copyable { var a: T }
struct G<T> where T: ~Copyable, T: Equatable { var a: Int }
struct H<T: ~Copyable, U> { var a: U; var b: [U] }
final class I<T: ~Copyable> { var a: T? = nil }
struct J<T: ~Copyable & Equatable>: ~Copyable { var a: T }
struct K<T: Equatable & ~Copyable>: ~Copyable { var a: T }
extension A: Copyable where T: Copyable {}
enum L<T: Equatable> { case a(T), b(T?) }
struct M<T: ~Copyable> { var a: T }
extension M: Copyable where T: Copyable {}
enum N<T: ~Copyable> { case a(T) }
extension N: Copyable where T: Copyable {}
