#include "cluster_lods.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <cfloat>
#include <cstddef>
#include <iterator>

namespace sf = sameframe;

namespace {

constexpr size_t kGroupClusters = 16;
constexpr float kNormalWeight = 0.01f;
// a group that keeps more of its triangles than this isn't worth another level
constexpr float kLeastReduction = 0.85f;
constexpr size_t kStride = sizeof(sf::Vec3);

struct Group {
    std::vector<uint32_t> clusters;
};

LodSphere toSphere(const meshopt_Bounds& bounds) {
    LodSphere sphere;
    std::copy(std::begin(bounds.center), std::end(bounds.center), sphere.center);
    // a little extra to cover rounding
    sphere.radius = bounds.radius * 1.0001f + 1e-6f;
    return sphere;
}

class Builder {
public:
    Builder(const std::vector<sf::Vec3>& positions, const std::vector<sf::Vec3>& normals)
        : positions_(positions), normals_(normals) {}

    ClusterLods build(const std::vector<uint32_t>& indices);

private:
    const float* points() const { return positions_[0].Elements; }
    void addClusters(const std::vector<uint32_t>& indices, const LodSphere* sphere, float error);
    void addCluster(const meshopt_Meshlet& meshlet, const uint32_t* vertices,
                    const uint8_t* triangles, const LodSphere* sphere, float error);
    std::vector<uint32_t> indicesOf(const Cluster& cluster) const;
    std::vector<Group> makeGroups(const ClusterLevel& level) const;
    std::vector<uint8_t> lockBorders(const std::vector<Group>& groups) const;
    void simplify(const Group& group, const std::vector<uint8_t>& locks);
    void finishLevels();

    const std::vector<sf::Vec3>& positions_;
    const std::vector<sf::Vec3>& normals_;
    ClusterLods out_;
};

void Builder::addCluster(const meshopt_Meshlet& meshlet, const uint32_t* vertices,
                         const uint8_t* triangles, const LodSphere* sphere, float error) {
    const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
        vertices, triangles, meshlet.triangle_count, points(), positions_.size(), kStride);
    Cluster cluster;
    cluster.bounds = toSphere(bounds);
    std::copy(std::begin(bounds.cone_axis), std::end(bounds.cone_axis), cluster.coneAxis);
    cluster.coneCutoff = bounds.cone_cutoff;
    cluster.lodSphere = sphere ? *sphere : cluster.bounds;
    cluster.error = error;
    cluster.firstVertex = static_cast<uint32_t>(out_.vertices.size());
    cluster.firstTriangle = static_cast<uint32_t>(out_.triangles.size());
    cluster.vertexCount = meshlet.vertex_count;
    cluster.triangleCount = meshlet.triangle_count;
    cluster.level = static_cast<uint32_t>(out_.levels.size());
    out_.vertices.insert(out_.vertices.end(), vertices, vertices + meshlet.vertex_count);
    for (uint32_t i = 0; i < meshlet.triangle_count; ++i) {
        const uint8_t* corners = triangles + size_t{i} * 3;
        for (size_t k = 0; k < 3; ++k) {
            const sf::Vec3 edge =
                positions_[vertices[corners[k]]] - positions_[vertices[corners[(k + 1) % 3]]];
            cluster.longestEdge = std::max(cluster.longestEdge, sf::length(edge));
        }
        out_.triangles.push_back(uint32_t{corners[0]} | uint32_t{corners[1]} << 8 |
                                 uint32_t{corners[2]} << 16);
    }
    out_.clusters.push_back(cluster);
}

void Builder::addClusters(const std::vector<uint32_t>& indices, const LodSphere* sphere,
                          float error) {
    constexpr size_t kFewest = kClusterTriangles / 3;
    constexpr float kSplit = 2.0f;
    std::vector<meshopt_Meshlet> meshlets(
        meshopt_buildMeshletsBound(indices.size(), kClusterVertices, kFewest));
    std::vector<uint32_t> vertices(indices.size());
    std::vector<uint8_t> triangles(indices.size());
    meshlets.resize(meshopt_buildMeshletsFlex(meshlets.data(), vertices.data(), triangles.data(),
                                              indices.data(), indices.size(), points(),
                                              positions_.size(), kStride, kClusterVertices, kFewest,
                                              kClusterTriangles, 0.0f, kSplit));
    for (const meshopt_Meshlet& meshlet : meshlets) {
        uint32_t* first = &vertices[meshlet.vertex_offset];
        uint8_t* corners = &triangles[meshlet.triangle_offset];
        meshopt_optimizeMeshlet(first, corners, meshlet.triangle_count, meshlet.vertex_count);
        addCluster(meshlet, first, corners, sphere, error);
    }
}

std::vector<uint32_t> Builder::indicesOf(const Cluster& cluster) const {
    std::vector<uint32_t> indices;
    indices.reserve(size_t{cluster.triangleCount} * 3);
    for (uint32_t i = 0; i < cluster.triangleCount; ++i) {
        const uint32_t corners = out_.triangles[cluster.firstTriangle + i];
        for (const uint32_t shift : {0u, 8u, 16u}) {
            indices.push_back(out_.vertices[cluster.firstVertex + (corners >> shift & 255)]);
        }
    }
    return indices;
}

std::vector<Group> Builder::makeGroups(const ClusterLevel& level) const {
    std::vector<uint32_t> indices;
    std::vector<uint32_t> counts;
    for (uint32_t i = 0; i < level.count; ++i) {
        const std::vector<uint32_t> part = indicesOf(out_.clusters[level.first + i]);
        indices.insert(indices.end(), part.begin(), part.end());
        counts.push_back(static_cast<uint32_t>(part.size()));
    }
    std::vector<uint32_t> groupOf(level.count);
    std::vector<Group> groups(meshopt_partitionClusters(
        groupOf.data(), indices.data(), indices.size(), counts.data(), counts.size(), points(),
        positions_.size(), kStride, kGroupClusters));
    for (uint32_t i = 0; i < level.count; ++i) {
        groups[groupOf[i]].clusters.push_back(level.first + i);
    }
    return groups;
}

// neighbouring groups can end up at different levels, so the vertices they share have to stay
std::vector<uint8_t> Builder::lockBorders(const std::vector<Group>& groups) const {
    constexpr uint32_t kUnused = UINT32_MAX;
    std::vector<uint32_t> owners(positions_.size(), kUnused);
    std::vector<uint8_t> locks(positions_.size());
    for (uint32_t i = 0; i < groups.size(); ++i) {
        for (const uint32_t index : groups[i].clusters) {
            const Cluster& cluster = out_.clusters[index];
            for (uint32_t v = 0; v < cluster.vertexCount; ++v) {
                const uint32_t vertex = out_.vertices[cluster.firstVertex + v];
                if (owners[vertex] == kUnused) owners[vertex] = i;
                if (owners[vertex] != i) locks[vertex] = meshopt_SimplifyVertex_Lock;
            }
        }
    }
    return locks;
}

void Builder::simplify(const Group& group, const std::vector<uint8_t>& locks) {
    std::vector<uint32_t> indices;
    std::vector<LodSphere> spheres;
    float error = 0.0f;
    for (const uint32_t index : group.clusters) {
        const Cluster& cluster = out_.clusters[index];
        const std::vector<uint32_t> part = indicesOf(cluster);
        indices.insert(indices.end(), part.begin(), part.end());
        spheres.push_back(cluster.lodSphere);
        error = std::max(error, cluster.error);
    }
    const float weights[] = {kNormalWeight, kNormalWeight, kNormalWeight};
    std::vector<uint32_t> fewer(indices.size());
    float added = 0.0f;
    fewer.resize(meshopt_simplifyWithAttributes(
        fewer.data(), indices.data(), indices.size(), points(), positions_.size(), kStride,
        normals_[0].Elements, kStride, weights, 3, locks.data(), indices.size() / 6 * 3, FLT_MAX,
        meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute, &added));
    if (fewer.empty() ||
        static_cast<float>(fewer.size()) > static_cast<float>(indices.size()) * kLeastReduction) {
        return;
    }
    // a parent is never better than its children, or a cluster could be drawn along with its parent
    error = std::max(error, added);
    const LodSphere sphere =
        toSphere(meshopt_computeSphereBounds(spheres[0].center, spheres.size(), sizeof(LodSphere),
                                             &spheres[0].radius, sizeof(LodSphere)));
    for (const uint32_t index : group.clusters) {
        out_.clusters[index].parentSphere = sphere;
        out_.clusters[index].parentError = error;
    }
    addClusters(fewer, &sphere, error);
}

void Builder::finishLevels() {
    const auto reach = [](const LodSphere& sphere) {
        const auto& c = sphere.center;
        return sf::length(sf::vec3(c[0], c[1], c[2])) + sphere.radius;
    };
    for (ClusterLevel& level : out_.levels) {
        level.leastError = FLT_MAX;
        for (uint32_t i = 0; i < level.count; ++i) {
            const Cluster& cluster = out_.clusters[level.first + i];
            level.leastError = std::min(level.leastError, cluster.error);
            level.mostParentError = std::max(level.mostParentError, cluster.parentError);
            out_.lodRadius = std::max(out_.lodRadius, reach(cluster.lodSphere));
            // the last ones have no parent, and an error too big to use
            if (cluster.parentError == FLT_MAX) continue;
            out_.lodRadius = std::max(out_.lodRadius, reach(cluster.parentSphere));
        }
    }
}

ClusterLods Builder::build(const std::vector<uint32_t>& indices) {
    size_t first = 0;
    addClusters(indices, nullptr, 0.0f);
    while (first < out_.clusters.size()) {
        ClusterLevel level;
        level.first = static_cast<uint32_t>(first);
        level.count = static_cast<uint32_t>(out_.clusters.size() - first);
        for (uint32_t i = 0; i < level.count; ++i) {
            Cluster& cluster = out_.clusters[level.first + i];
            cluster.parentSphere = cluster.lodSphere;
            cluster.parentError = FLT_MAX;
        }
        first = out_.clusters.size();
        out_.levels.push_back(level);
        if (level.count == 1 || out_.levels.size() == kMaxClusterLevels) break;
        const std::vector<Group> groups = makeGroups(level);
        const std::vector<uint8_t> locks = lockBorders(groups);
        for (const Group& group : groups) simplify(group, locks);
    }
    finishLevels();
    return std::move(out_);
}

}

ClusterLods makeClusterLods(const std::vector<sf::Vec3>& positions,
                            const std::vector<sf::Vec3>& normals,
                            const std::vector<uint32_t>& indices) {
    return Builder(positions, normals).build(indices);
}
