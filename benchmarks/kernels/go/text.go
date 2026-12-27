package main

import (
	"fmt"
	"os"
	"strconv"
	"strings"
)

func main() {
	blocks := 160
	if len(os.Args) > 1 {
		if n, err := strconv.Atoi(os.Args[1]); err == nil {
			blocks = n
		}
	}
	var b strings.Builder
	b.Grow(blocks * 65536)
	for blk := 0; blk < blocks; blk++ {
		for i := 0; i < 1023; i++ {
			b.WriteString("alpha,beta,gamma,delta,epsilon,zeta,eta,theta,iota,kappa,lambda,")
		}
		b.WriteString("alpha,beta,gamma,delta,epsilon,zeta,eta,theta,iota,kappa,NEEDLE,")
	}
	text := b.String()

	found := 0
	pos := 0
	for pos < len(text) {
		rel := strings.Index(text[pos:], "NEEDLE")
		if rel < 0 {
			break
		}
		found++
		pos += rel + 6
	}

	pieces := 0
	charsSum := 0
	rest := text
	for {
		idx := strings.IndexByte(rest, ',')
		if idx < 0 {
			pieces++
			charsSum += len(rest)
			break
		}
		pieces++
		charsSum += idx
		rest = rest[idx+1:]
	}

	fmt.Printf("%d %d %d\n", found, pieces, charsSum)
}
