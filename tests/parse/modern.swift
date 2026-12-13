// Swift 5.9–6 syntax: modern types and statements

// suppressed conformances; a value as a generic argument; a member of a parenthesized type
struct Token: ~Copyable, ~Escapable {}
func lay<T: Sendable & ~Copyable>(_ t: T.Type) {}
var matrix: InlineArray<9, Float>
let grid = InlineArray<4, Int>(repeating: 0)
struct Evaluate<each Input> where Output == Expression<repeat (each Input).Output, Output> {}

// typed throws in a function type
func bytes<E: Error, R: ~Copyable>(_ body: (UnsafeRawBufferPointer) throws(E) -> R) throws(E) -> R {}

// in a coroutine accessor `yield` is a statement; elsewhere a name
struct Box {
    var value: Int {
        _read { yield storage }
        _modify { yield &storage }
    }
}
yield(3)

// an attribute that is a generic type
struct Stack { init(@ProtocolStackBuilder<TCP> _ builder: () -> TCP) {} }

// key paths from a tuple or a collection type
let first = \(URL?, Int).0
let count = \[Int].count

// `each` as a name, the next case on the same line
if each { run(each: false) }
switch w { case 0: a(); tag = "a" case 1: b() default: c() }

// a macro's trailing closure is its own; @attached's conformances are expressions
let p = #Predicate<Item> { $0.ok }
@attached(extension, conformances: Observation.Observable, names: named(init), arbitrary)
macro Model() = #externalMacro(module: "M", type: "T")

// from the SDK's interfaces: an attribute's type with a member, a type attribute's arguments
// as tokens
func sections(@IntentItemSection<Result>.Builder _ build: () -> [Int]) {}
typealias Proc = @convention(c, cType: "Tcl_FSStatProc *") (OpaquePointer?) -> Int32

// a type where an expression is, when it cannot be read as one: TypeExpression holds the type
let handlers = [(Int) -> Int]()
let values = [String: any Sendable]()
