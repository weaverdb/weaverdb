package org.weaverdb.vector;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.PriorityQueue;
import java.util.concurrent.ConcurrentHashMap;

/**
 * Simple brute-force vector store for demos and tiny in-memory workloads.
 *
 * <p><b>Not a production ANN engine.</b> Prefer native pgvector indexes
 * ({@code hnsw}/{@code ivfflat}) with {@code org.weaverdb.vector.pg} codecs
 * for similarity search. See {@code org.weaverdb.vector.README.md}.
 *
 * Useful for:
 * - Prototyping
 * - Small-to-medium collections (&lt; ~50k vectors)
 * - Exact search (no approximation)
 */
public class InMemoryVectorStore implements VectorStore {

    private final Map<String, Entry> vectors = new ConcurrentHashMap<>();
    private final DistanceFunction distanceFunction;
    private final DistanceStrategy strategy;

    public InMemoryVectorStore() {
        this(DistanceStrategy.SQUARED_EUCLIDEAN);
    }

    public InMemoryVectorStore(DistanceStrategy strategy) {
        this.strategy = Objects.requireNonNull(strategy);
        this.distanceFunction = Objects.requireNonNull(strategy.function,
                "DistanceStrategy.CUSTOM requires a DistanceFunction");
    }

    /** Advanced constructor if you want to supply a custom distance function. */
    public InMemoryVectorStore(DistanceFunction distanceFunction, DistanceStrategy strategy) {
        this.distanceFunction = Objects.requireNonNull(distanceFunction);
        this.strategy = strategy != null ? strategy : DistanceStrategy.CUSTOM;
    }

    @Override
    public void add(String id, Vector vector, Object metadata) {
        vectors.put(id, new Entry(vector, metadata));
    }

    @Override
    public void remove(String id) {
        vectors.remove(id);
    }

    @Override
    public List<VectorMatch> search(Vector query, int topK) {
        return searchInternal(query, topK, Double.POSITIVE_INFINITY);
    }

    @Override
    public List<VectorMatch> search(Vector query, int topK, double minSimilarity) {
        // Convert minimum similarity threshold to maximum allowed distance.
        double threshold;
        switch (strategy) {
            case COSINE_DISTANCE:
                threshold = 1.0 - minSimilarity;
                break;
            case INNER_PRODUCT:
                threshold = -minSimilarity;
                break;
            default:
                threshold = Double.POSITIVE_INFINITY;
                break;
        }
        return searchInternal(query, topK, threshold);
    }

    private List<VectorMatch> searchInternal(Vector query, int topK, double maxDistance) {
        Objects.requireNonNull(query, "query");
        if (topK <= 0) {
            return Collections.emptyList();
        }

        // Max-heap by distance so the worst candidate currently in top-K is at the head.
        PriorityQueue<VectorMatch> best = new PriorityQueue<>(
                topK + 1,
                Comparator.comparingDouble(VectorMatch::distance).reversed()
        );

        for (Map.Entry<String, Entry> e : vectors.entrySet()) {
            double dist = distanceFunction.distance(query, e.getValue().vector);
            if (Double.isNaN(dist) || dist > maxDistance) {
                continue;
            }
            if (best.size() == topK && dist >= best.peek().distance()) {
                continue;
            }

            VectorMatch match = new VectorMatch(
                    e.getKey(),
                    e.getValue().vector,
                    e.getValue().metadata,
                    toScore(dist),
                    dist
            );

            best.offer(match);
            if (best.size() > topK) {
                best.poll();
            }
        }

        List<VectorMatch> results = new ArrayList<>(best.size());
        while (!best.isEmpty()) {
            results.add(best.poll());
        }
        Collections.reverse(results); // best (smallest distance) first
        return results;
    }

    private double toScore(double distance) {
        switch (strategy) {
            case SQUARED_EUCLIDEAN:
            case EUCLIDEAN:
            case INNER_PRODUCT:
                return -distance;
            case COSINE_DISTANCE:
                return 1.0 - distance;
            default:
                return -distance;
        }
    }

    @Override
    public int size() {
        return vectors.size();
    }

    @Override
    public void clear() {
        vectors.clear();
    }

    private static class Entry {
        final Vector vector;
        final Object metadata;

        Entry(Vector vector, Object metadata) {
            this.vector = vector;
            this.metadata = metadata;
        }
    }

    @FunctionalInterface
    public interface DistanceFunction {
        double distance(Vector a, Vector b);
    }

    /**
     * Built-in distance strategies. This makes it easy to know which metric
     * the store is using for score conversion and filtering.
     */
    public enum DistanceStrategy {
        SQUARED_EUCLIDEAN(VectorFunctions::squaredEuclidean),
        EUCLIDEAN(VectorFunctions::euclidean),
        COSINE_DISTANCE(VectorFunctions::cosineDistance),
        INNER_PRODUCT((a, b) -> -VectorFunctions.innerProduct(a, b)),
        CUSTOM(null); // used when supplying a completely custom function

        final DistanceFunction function;

        DistanceStrategy(DistanceFunction function) {
            this.function = function;
        }
    }
}
