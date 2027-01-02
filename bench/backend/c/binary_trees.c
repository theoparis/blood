#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Node {
    struct Node *left;
    struct Node *right;
} Node;

static Node *bottom_up_tree(int depth) {
    Node *n = (Node *)malloc(sizeof(Node));
    if (!n) {
        return NULL;
    }
    if (depth > 0) {
        n->left = bottom_up_tree(depth - 1);
        n->right = bottom_up_tree(depth - 1);
    } else {
        n->left = NULL;
        n->right = NULL;
    }
    return n;
}

static void free_tree(Node *n) {
    if (!n) {
        return;
    }
    free_tree(n->left);
    free_tree(n->right);
    free(n);
}

static int64_t item_check(const Node *n) {
    if (!n->left) {
        return 1;
    }
    return 1 + item_check(n->left) + item_check(n->right);
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    int max_depth = small ? 10 : 15;
    const int min_depth = 4;
    int stretch_depth = max_depth + 1;
    uint64_t checksum = 0;

    Node *stretch = bottom_up_tree(stretch_depth);
    if (!stretch) {
        return 1;
    }
    checksum += (uint64_t)item_check(stretch);
    free_tree(stretch);

    for (int depth = min_depth; depth <= max_depth; depth += 2) {
        uint32_t iterations = 1u << (uint32_t)(max_depth - depth + min_depth);
        for (uint32_t i = 0; i < iterations; i++) {
            Node *tree = bottom_up_tree(depth);
            if (!tree) {
                return 1;
            }
            checksum += (uint64_t)item_check(tree);
            free_tree(tree);
        }
    }
    printf("%llu\n", (unsigned long long)checksum);
    return 0;
}
