#include <stdint.h>

// --- 指令定義 ---
#define BN_SUM4(rd, rs1, rs2) \
    asm volatile (".insn r 0x0b, 0, 0, %0, %1, %2" : "=r" (rd) : "r" (rs1), "r" (rs2))
#define BN_STORE(rs1, rs2) \
    asm volatile (".insn r 0x0b, 0, 1, x0, %0, %1" :: "r" (rs1), "r" (rs2))
#define BN_SUM8(rd, rs1, rs2) \
    asm volatile (".insn r 0x0b, 0, 2, %0, %1, %2" : "=r" (rd) : "r" (rs1), "r" (rs2))

// --- 輔助函式 ---
uint32_t pack_activations(int8_t a0, int8_t a1, int8_t a2, int8_t a3) {
    uint32_t res = 0;
    res |= ((uint8_t)a0) << 0;
    res |= ((uint8_t)a1) << 8;
    res |= ((uint8_t)a2) << 16;
    res |= ((uint8_t)a3) << 24;
    return res;
}

uint8_t pack_weights_8bit(int w0, int w1, int w2, int w3) {
    uint8_t res = 0;
    // Helper to map logic values to bit pairs
    // 1->01, -1->10, 0->00, 99(Reserved)->11
    #define ENC(w) ((w)==1 ? 1 : ((w)==-1 ? 2 : ((w)==99 ? 3 : 0)))
    res |= (ENC(w0) & 0x3) << 0;
    res |= (ENC(w1) & 0x3) << 2;
    res |= (ENC(w2) & 0x3) << 4;
    res |= (ENC(w3) & 0x3) << 6;
    return res;
}

int main() {
    // 準備測試資料
    // Act: 10, 10, 10, 10
    uint32_t acts = pack_activations(10, 10, 10, 10);
    // Weight: +1, +1, +1, +1 (0x55)
    uint32_t w_ones = pack_weights_8bit(1, 1, 1, 1);

    // ============================================================
    // Test 1: Accumulator Reset Test (累加器歸零測試)
    // ============================================================
    int res1 = 0, res2 = 0;
    
    // 第一次運算: 10*1*4 = 40
    BN_SUM4(res1, acts, w_ones);
    
    // 第二次運算: 應該還是 40。
    // 如果硬體沒清空 Accumulator，這裡可能會變成 40+40=80
    BN_SUM4(res2, acts, w_ones);

    if (res1 != 40 || res2 != 40) {
        // Fail: Accumulator not reset between calls
        return 1; 
    }

    
    // ============================================================
    // Test 2: Weight Persistence Test (權重持久性測試)
    // ============================================================
    // 1. 寫入權重 (全 +1)
    BN_STORE(w_ones, w_ones);

    // 2. 執行大量無關運算 (干擾 CPU 狀態)
    // 使用 volatile 防止編譯器優化掉迴圈
    for(int i=0; i < 500; i++) {
        asm volatile ("nop");
        asm volatile ("nop");
        asm volatile ("nop");
        asm volatile ("nop");
        asm volatile ("nop");
    }

    // 3. 讀取並運算 (BN.SUM8)
    // 如果權重丟失或被重置為 0，結果會是 0
    int pers_res = 0;
    BN_SUM8(pers_res, acts, acts); // 8個 act 都是 10, 權重都是 1 -> 80
    asm volatile ("nop");
    asm volatile ("nop");
    asm volatile ("nop");
    if (pers_res != 80) {
        // Fail: Weights lost after idle time
        return 2;
    }

    // ============================================================
    // Test 3: Double Load-Use Hazard (雙重載入危險測試)
    // ============================================================
    // 測試同時從 Memory 載入兩個運算元，並立即給 BN 指令使用
    
    volatile uint32_t mem_acts = acts;    // 10,10,10,10
    volatile uint32_t mem_weights = w_ones; // +1,+1,+1,+1
    int hazard_res = 0;

    // 組合語言強制順序：
    // LW t0 (acts)
    // LW t1 (weights)
    // BN.SUM4 t2, t0, t1  <-- Hazard! t1 is from prev cycle, t0 from 2 cycles ago
    // 你的 Control Unit 必須能同時處理這兩個 Stall
    asm volatile (
        "lw t0, 0(%1)\n\t"
        "lw t1, 0(%2)\n\t"
        ".insn r 0x0b, 0, 0, %0, t0, t1\n\t" // BN.SUM4 hazard_res, t0, t1
        : "=r" (hazard_res)
        : "r" (&mem_acts), "r" (&mem_weights)
        : "t0", "t1"
    );

    if (hazard_res != 40) {
        // Fail: Hazard logic failed (likely read old value for t1)
        return 3;
    }
    
    
    // ============================================================
    // Test 3: Double Load-Use Hazard (CPU Stress) [Fixed Version]
    // ============================================================
    volatile uint32_t m_acts = acts;
    volatile uint32_t m_w = w_ones;
    int h_res = 0;
    
    // 方法：分開載入，確保數據穩定
    register int t0 asm("t0");
    register int t1 asm("t1");

    // 1. 強制載入到 t0, t1
    asm volatile ("lw t0, 0(%0)" :: "r" (&m_acts));
    asm volatile ("lw t1, 0(%0)" :: "r" (&m_w));

    // 2. 插入大量 NOP (5個週期足夠讓 LW 走到 WB)
    asm volatile ("nop");
    asm volatile ("nop");
    asm volatile ("nop");
    asm volatile ("nop");
    asm volatile ("nop");

    // 3. 執行運算
    asm volatile (
        ".insn r 0x0b, 0, 0, %0, t0, t1\n\t"
        : "=r" (h_res) 
        : "r" (t0), "r" (t1) // 顯式依賴，告訴編譯器 t0, t1 被用到了
    );
    
    // 4. 結果等待 NOP
    asm volatile ("nop");
    asm volatile ("nop");
    asm volatile ("nop");

    if (h_res != 40) return 3;
    // ============================================================
    // Test 4: Reserved Encoding '11' Test (保留編碼測試)
    // ============================================================
    // 根據 Chisel 邏輯，'11' 應該被當作 0 (Skip)
    
    // Weight: +1, 11(Reserved), -1, +1
    // Binary: 01 11 10 01
    // Expected logic: 10*1 + 10*(skip) + 10*(-1) + 10*1 = 10 + 0 - 10 + 10 = 10
    uint32_t w_reserved = pack_weights_8bit(1, 99, -1, 1); 

    int reserv_res = 0;
    BN_SUM4(reserv_res, acts, w_reserved);

    if (reserv_res != 10) {
        // Fail: Reserved bits '11' caused unexpected behavior
        // 如果變成了 30 (10+10-10+10)，代表 '11' 被當成了 +1
        // 如果變成了 -10 (10-10-10+10)，代表 '11' 被當成了 -1
        return 4;
    }
    // ============================================================
    // All Passed
    // ============================================================
    return 777;
}