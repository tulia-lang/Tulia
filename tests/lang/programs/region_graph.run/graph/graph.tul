import std.collections;

pub struct Edge {
    pub from: usize;
    pub to: usize;
}

pub struct Graph {
    pub nodes: usize;
    pub adj: collections.Vec![collections.Vec![usize]];
}

pub fun build_in_region(r: *mut Region, nodes: usize, edges: []Edge) -> Graph {
    var adj = collections.Vec![collections.Vec![usize]]@(region: r)();
    for _ <- 0..nodes {
        adj.push(collections.Vec![usize]@(region: r)());
    }
    for e <- edges {
        adj[e.from].push(e.to);
    }
    return Graph.{ nodes: nodes, adj: move adj };
}
