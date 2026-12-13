// What msf_sema_ty_decl says of a type alias's name: MSF_SEMA_TYPE_ALIAS, its declaration and the
// type it names (another alias in it too); one of type parameters: its declaration alone
typealias Num = Int
typealias Handler = (Int) -> Void
typealias Again = Handler
typealias Pair<T> = (T, T)
typealias Metatype = AnyObject.Type
let a: Num = 1
let h: Handler = { _ in }
let g: Again = h
let p: Pair<Int> = (1, 2)
let v: Void = ()
let m: Metatype? = nil
