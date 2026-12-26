package org.weaverdb.vector;

import java.util.List;
import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;
import org.weaverdb.vector.InMemoryVectorStore.DistanceStrategy;

public class InMemoryVectorStoreTest {

    @Test
    public void euclideanReturnsStrictlyBestFirstOrder() {
        InMemoryVectorStore store = new InMemoryVectorStore(DistanceStrategy.EUCLIDEAN);
        // Insert in scrambled order with enough items that heap-array order differs from sorted order.
        int[] coords = {9, 3, 7, 1, 5, 10, 2, 8, 4, 6, 0};
        for (int c : coords) {
            store.add("v" + c, Vector.of((float) c, 0.0f), c);
        }

        List<VectorMatch> top5 = store.search(Vector.of(0.0f, 0.0f), 5);
        Assertions.assertEquals(5, top5.size());
        Assertions.assertEquals(List.of("v0", "v1", "v2", "v3", "v4"),
                top5.stream().map(VectorMatch::id).toList());
        for (int i = 1; i < top5.size(); i++) {
            Assertions.assertTrue(top5.get(i - 1).distance() <= top5.get(i).distance(),
                    "distances must be non-decreasing");
            Assertions.assertTrue(top5.get(i - 1).score() >= top5.get(i).score(),
                    "scores must be non-increasing");
        }
    }

    @Test
    public void cosineDistanceAndMinSimilarityThreshold() {
        InMemoryVectorStore store = new InMemoryVectorStore(DistanceStrategy.COSINE_DISTANCE);
        store.add("identical", Vector.of(1.0f, 0.0f), null);     // cos = 1.0, dist = 0.0
        store.add("close", Vector.of(0.9f, 0.43589f), null);     // cos ~ 0.9, dist ~ 0.1
        store.add("diag", Vector.of(1.0f, 1.0f), null);          // cos ~ 0.707, dist ~ 0.293
        store.add("ortho", Vector.of(0.0f, 1.0f), null);         // cos = 0.0, dist = 1.0
        store.add("opposite", Vector.of(-1.0f, 0.0f), null);     // cos = -1.0, dist = 2.0

        Vector query = Vector.of(1.0f, 0.0f);

        List<VectorMatch> all = store.search(query, 5);
        Assertions.assertEquals(
                List.of("identical", "close", "diag", "ortho", "opposite"),
                all.stream().map(VectorMatch::id).toList());

        List<VectorMatch> filtered = store.search(query, 5, 0.8);
        Assertions.assertEquals(
                List.of("identical", "close"),
                filtered.stream().map(VectorMatch::id).toList());
        for (VectorMatch m : filtered) {
            Assertions.assertTrue(m.score() >= 0.8,
                    "filtered match score should be >= minSimilarity, got " + m.score());
        }
    }

    @Test
    public void innerProductReturnsHighestDotProductFirst() {
        InMemoryVectorStore store = new InMemoryVectorStore(DistanceStrategy.INNER_PRODUCT);
        store.add("neg", Vector.of(-2.0f, 0.0f), null);   // dot = -2
        store.add("zero", Vector.of(0.0f, 5.0f), null);   // dot = 0
        store.add("low", Vector.of(1.0f, 0.0f), null);    // dot = 1
        store.add("mid", Vector.of(3.0f, 0.0f), null);    // dot = 3
        store.add("high", Vector.of(5.0f, 0.0f), null);   // dot = 5

        Vector query = Vector.of(1.0f, 0.0f);

        List<VectorMatch> top3 = store.search(query, 3);
        Assertions.assertEquals(List.of("high", "mid", "low"),
                top3.stream().map(VectorMatch::id).toList());
        Assertions.assertEquals(5.0, top3.get(0).score(), 1e-6);
        Assertions.assertEquals(-5.0, top3.get(0).distance(), 1e-6);

        List<VectorMatch> filtered = store.search(query, 5, 2.0);
        Assertions.assertEquals(List.of("high", "mid"),
                filtered.stream().map(VectorMatch::id).toList());
    }

    @Test
    public void nonPositiveTopKReturnsEmpty() {
        InMemoryVectorStore store = new InMemoryVectorStore(DistanceStrategy.SQUARED_EUCLIDEAN);
        store.add("a", Vector.of(1.0f, 0.0f), null);

        Assertions.assertTrue(store.search(Vector.of(1.0f, 0.0f), 0).isEmpty());
        Assertions.assertTrue(store.search(Vector.of(1.0f, 0.0f), -1).isEmpty());
    }
}
