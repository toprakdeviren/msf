func use(_ holder: Holder) {
    let a: String = holder.$count
    let b: String = holder.count
    let c: Int = holder.$name
    let d: Int = holder.name
    let e: String = holder.$number
    let f: String = holder.number
    let g: String = holder.$late
    let h: String = holder.late
    let i: String = holder.plain
    let j: KeyPath<Holder, Int> = \Holder.$count
    let k: Int = holder.$count
}
