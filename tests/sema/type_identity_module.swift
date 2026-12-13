import Foundation
// a type of the file's module that hides Foundation's of the same name: two types, never one
struct Data { var x = 0 }
let d = "abc".data(using: .utf8)!
let n = d.count
let mine = Data()
let e: Foundation.Data = d
let bad: Foundation.Data = mine
func g(_ v: Foundation.Data) -> Int { v.count }
let h = g(d)
