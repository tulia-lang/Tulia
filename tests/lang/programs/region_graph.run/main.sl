//@ kind: program
import graph;
import algo;

fun main() {
    const dag = [
        graph.Edge.{ from: 0, to: 1 },
        graph.Edge.{ from: 0, to: 2 },
        graph.Edge.{ from: 1, to: 3 },
        graph.Edge.{ from: 2, to: 3 },
        graph.Edge.{ from: 3, to: 4 },
    ];
    match algo.topo_sort(dag[..], 5) {
        Result.Ok(order) => {
            var line = String("topo:");
            for u <- order[..] { line.extend(f" {u}" as str); }
            println(line);
        }
        Result.Err(e) => { println(e); }
    }
    println(f"hops={algo.shortest_hops(dag[..], 5, 0, 4)}");
    const cyc = [
        graph.Edge.{ from: 0, to: 1 },
        graph.Edge.{ from: 1, to: 0 },
    ];
    match algo.topo_sort(cyc[..], 2) {
        Result.Ok(_) => { println("unexpected"); }
        Result.Err(e) => { println(e); }
    }
}
