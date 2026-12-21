extern int dep_value;
extern int dep_func(int);

__attribute__((tls_model("initial-exec"))) __thread int tv = 7;

int fix_inited;
int *fix_dep_ptr = &dep_value;

int fix_add(int a, int b) {
    return a + b;
}

int (*fix_table[2])(int, int) = {fix_add, fix_add};

int fix_call_dep(int x) {
    return dep_func(x);
}

int *fix_tv_addr(void) {
    return &tv;
}

static void init_one(void) {
    fix_inited = 1;
}

__attribute__((section(".init_array"), used)) static void (*init_ptr)(void) = init_one;
