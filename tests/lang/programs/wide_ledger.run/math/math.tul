pub packed struct EntryBits {
    pub code: u16;
    pub flags: u8;
    pub amount: i32;
}

pub fun wide_checksum(amounts: []i64) -> u192 {
    var acc: u192 = (1 as u192) << 128;
    for a <- amounts {
        const term: u192 = (a as u192).wrapping_mul(2654435761 as u192);
        acc = acc.wrapping_add(term).rotl(7 as u192);
    }
    return acc;
}

pub fun simd_sum4(a: [4]i64, b: [4]i64) -> i64 {
    const va = Simd![i64, 4].from_array(a);
    const vb = Simd![i64, 4].from_array(b);
    const prod = (va * vb).to_array();
    return prod[0] + prod[1] + prod[2] + prod[3];
}

pub fun exact_share(total: i64, parts: i64) -> bigrat {
    return (total as bigrat) / (parts as bigrat);
}
