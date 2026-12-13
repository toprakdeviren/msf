// A generic parameter of the type an extension extends (`Wrapped` of Optional, `Element` of Array,
// `T` of the file's Box) is seen in the extension before a type of the same name at the file's top
struct Wrapped {}
struct Element {}
struct T {}
struct Box<T> { var v: T }
extension Optional { func orElse(_ d: Wrapped) -> Wrapped { self ?? d } }
extension Array { func firstOr(_ d: Element) -> Element { first ?? d } }
extension Box { func get() -> T { v } }
let o: Int? = 4
let p = o.orElse(2)
let r: String = p
let arr = [1, 2]
let f = arr.firstOr(3)
let g: String = f
let box = Box(v: 1)
let h = box.get()
let i: String = h
