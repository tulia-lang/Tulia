use std::env;

fn main() {
    let blocks: usize = env::args()
        .nth(1)
        .and_then(|s| s.parse().ok())
        .unwrap_or(160);
    let mut buf = String::with_capacity(blocks * 65536);
    for _ in 0..blocks {
        for _ in 0..1023 {
            buf.push_str("alpha,beta,gamma,delta,epsilon,zeta,eta,theta,iota,kappa,lambda,");
        }
        buf.push_str("alpha,beta,gamma,delta,epsilon,zeta,eta,theta,iota,kappa,NEEDLE,");
    }
    let text = buf.as_str();

    let mut found: usize = 0;
    let mut pos: usize = 0;
    while pos < text.len() {
        match text[pos..].find("NEEDLE") {
            Some(rel) => {
                found += 1;
                pos += rel + 6;
            }
            None => break,
        }
    }

    let mut pieces: usize = 0;
    let mut chars_sum: usize = 0;
    for part in text.split(',') {
        pieces += 1;
        chars_sum += part.len();
    }

    println!("{found} {pieces} {chars_sum}");
}
