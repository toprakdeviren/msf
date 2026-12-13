// tests/scope: a module of two files (list.txt's module column), with module_b.swift
struct Box { var count = 0 }
typealias Crate = Box
protocol Sized { var size: Int { get } }
extension Sized where Self: Named { func label() -> String { name + "\(size)" } }
protocol Named { var name: String { get } }
func shared() -> Int { 1 }
