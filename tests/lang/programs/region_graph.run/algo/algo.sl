import std.collections;
import graph;

pub fun topo_sort(edges: []graph.Edge, nodes: usize) -> Result![collections.Vec![usize], String] {
    return region r {
        const g = graph.build_in_region(r, nodes, edges);
        var indeg = collections.Vec![usize]@(region: r)();
        for _ <- 0..nodes { indeg.push(0); }
        for u <- 0..nodes {
            for v <- g.adj[u][..] { indeg[v] += 1; }
        }
        var q = collections.Deque![usize]@(region: r)();
        for u <- 0..nodes {
            if indeg[u] == 0 { q.push_back(u); }
        }
        var order = collections.Vec![usize]();
        for not q.is_empty() {
            if var Option.Some(u) = q.pop_front() {
                order.push(u);
                for v <- g.adj[u][..] {
                    indeg[v] -= 1;
                    if indeg[v] == 0 { q.push_back(v); }
                }
            }
        }
        const res: Result![collections.Vec![usize], String] = if order.len() != nodes {
            yield Result![collections.Vec![usize], String].Err(String("cycle detected"));
        } else {
            yield Result![collections.Vec![usize], String].Ok(move order);
        };
        yield move res;
    };
}

pub fun shortest_hops(edges: []graph.Edge, nodes: usize, start: usize, goal: usize) -> i64 {
    return region r {
        const g = graph.build_in_region(r, nodes, edges);
        var dist = collections.Vec![i64]@(region: r)();
        for _ <- 0..nodes { dist.push(-1); }
        var q = collections.Deque![usize]@(region: r)();
        dist[start] = 0;
        q.push_back(start);
        for not q.is_empty() {
            if var Option.Some(u) = q.pop_front() {
                for v <- g.adj[u][..] {
                    if dist[v] == -1 {
                        dist[v] = dist[u] + 1;
                        q.push_back(v);
                    }
                }
            }
        }
        yield dist[goal];
    };
}
