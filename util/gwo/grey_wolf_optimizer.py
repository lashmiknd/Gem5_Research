# Grey Wolf Optimizer (GWO) implementation for integration with gem5
# Reference: Mirjalili, S., Mirjalili, S. M., & Lewis, A. (2014). Grey Wolf Optimizer. Advances in Engineering Software, 69, 46-61.

import numpy as np

class GreyWolfOptimizer:
    def __init__(self, obj_func, dim, num_agents=5, max_iter=100, lb=0, ub=1):
        self.obj_func = obj_func
        self.dim = dim
        self.num_agents = num_agents
        self.max_iter = max_iter
        self.lb = lb
        self.ub = ub

    def optimize(self):
        # Initialize the positions of search agents
        positions = np.random.uniform(self.lb, self.ub, (self.num_agents, self.dim))
        alpha_pos = np.zeros(self.dim)
        alpha_score = float('inf')
        beta_pos = np.zeros(self.dim)
        beta_score = float('inf')
        delta_pos = np.zeros(self.dim)
        delta_score = float('inf')

        for l in range(self.max_iter):
            for i in range(self.num_agents):
                # Boundary check
                positions[i] = np.clip(positions[i], self.lb, self.ub)
                fitness = self.obj_func(positions[i])
                if fitness < alpha_score:
                    alpha_score = fitness
                    alpha_pos = positions[i].copy()
                elif fitness < beta_score:
                    beta_score = fitness
                    beta_pos = positions[i].copy()
                elif fitness < delta_score:
                    delta_score = fitness
                    delta_pos = positions[i].copy()
            a = 2 - l * (2 / self.max_iter)
            for i in range(self.num_agents):
                for j in range(self.dim):
                    r1, r2 = np.random.rand(), np.random.rand()
                    A1 = 2 * a * r1 - a
                    C1 = 2 * r2
                    D_alpha = abs(C1 * alpha_pos[j] - positions[i, j])
                    X1 = alpha_pos[j] - A1 * D_alpha

                    r1, r2 = np.random.rand(), np.random.rand()
                    A2 = 2 * a * r1 - a
                    C2 = 2 * r2
                    D_beta = abs(C2 * beta_pos[j] - positions[i, j])
                    X2 = beta_pos[j] - A2 * D_beta

                    r1, r2 = np.random.rand(), np.random.rand()
                    A3 = 2 * a * r1 - a
                    C3 = 2 * r2
                    D_delta = abs(C3 * delta_pos[j] - positions[i, j])
                    X3 = delta_pos[j] - A3 * D_delta

                    positions[i, j] = (X1 + X2 + X3) / 3
        return alpha_score, alpha_pos

# Example usage (to be removed/commented out in production):
# def sphere(x):
#     return np.sum(x**2)
# gwo = GreyWolfOptimizer(sphere, dim=5, num_agents=10, max_iter=50, lb=-10, ub=10)
# best_score, best_pos = gwo.optimize()
# print('Best score:', best_score)
# print('Best position:', best_pos)
