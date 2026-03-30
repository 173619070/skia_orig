/*
 * Minimal resource-cache interface for ported thread-safe cache behavior.
 */

#ifndef GrResourceCache_DEFINED
#define GrResourceCache_DEFINED

class GrResourceCache {
public:
    bool overBudget() const { return fOverBudget; }
    void setOverBudget(bool overBudget) { fOverBudget = overBudget; }

private:
    bool fOverBudget = false;
};

#endif
