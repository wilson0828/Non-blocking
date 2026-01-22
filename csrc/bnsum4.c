#include <stdint.h>

// ============================================================
// 指令定義 (RISC-V Custom Instructions)
// ============================================================
// 格式: .insn r opcode, func3, func7, rd, rs1, rs2
// opcode=0x0b (custom-0)

// BN.SUM4: rd = sum(rs1[i] * rs2[i]) for i in 0..3
#define BN_SUM4(rd, rs1, rs2) \
    asm volatile (".insn r 0x0b, 0, 0, %0, %1, %2" : "=r" (rd) : "r" (rs1), "r" (rs2))

// BN.STORE: Internal_Weight_Reg = {rs1, rs2}
#define BN_STORE(rs1, rs2) \
    asm volatile (".insn r 0x0b, 0, 1, x0, %0, %1" :: "r" (rs1), "r" (rs2))

// BN.SUM8: rd = sum(rs1[i] * w[i]) + sum(rs2[j] * w[j+4]) using Internal Weights
#define BN_SUM8(rd, rs1, rs2) \
    asm volatile (".insn r 0x0b, 0, 2, %0, %1, %2" : "=r" (rd) : "r" (rs1), "r" (rs2))

// ============================================================
// 輔助巨集與函式
// ============================================================

// 簡單的錯誤檢查巨集
#define CHECK(cond, code) if (!(cond)) { return code; }

// Pack 4個 8-bit Activations 到一個 32-bit 暫存器
uint32_t pack_activations(int8_t a0, int8_t a1, int8_t a2, int8_t a3) {
    uint32_t res = 0;
    res |= ((uint32_t)(uint8_t)a0) << 0;
    res |= ((uint32_t)(uint8_t)a1) << 8;
    res |= ((uint32_t)(uint8_t)a2) << 16;
    res |= ((uint32_t)(uint8_t)a3) << 24;
    return res;
}

// Pack 4個權重 (邏輯值轉換為 2-bit 編碼)
// 1->01, -1->10, 0->00, Reserved->11
uint8_t pack_weights_8bit(int w0, int w1, int w2, int w3) {
    uint8_t res = 0;
    #define ENC(w) ((w)==1 ? 1 : ((w)==-1 ? 2 : ((w)==99 ? 3 : 0)))
    res |= (ENC(w0) & 0x3) << 0;
    res |= (ENC(w1) & 0x3) << 2;
    res |= (ENC(w2) & 0x3) << 4;
    res |= (ENC(w3) & 0x3) << 6;
    return res;
}

// ============================================================
// Main
// ============================================================
int main() {
    // --- 準備資料 ---
    // Act Positive: 10, 10, 10, 10
    uint32_t acts_pos = pack_activations(10, 10, 10, 10);
    // Act Mixed: 10, -5, 20, -10
    uint32_t acts_mix = pack_activations(10, -5, 20, -10);
    
    // Weight All +1
    uint32_t w_ones = pack_weights_8bit(1, 1, 1, 1);
    // Weight Mixed: +1, -1, +1, -1
    uint32_t w_mix  = pack_weights_8bit(1, -1, 1, -1);

    int res = 0;

    // ============================================================
    // Test 1: Accumulator Reset Test
    // ============================================================
    // 驗證連續呼叫指令時，Accumulator 是否有正確清空
    BN_SUM4(res, acts_pos, w_ones); // 10*1*4 = 40
    CHECK(res == 40, 101);

    BN_SUM4(res, acts_pos, w_ones); // 應該還是 40，如果變成 80 代表硬體沒清零
    CHECK(res == 40, 102);

    // ============================================================
    // Test 2: Weight Persistence Test (權重暫存器)
    // ============================================================
    // 測試寫入內部權重後，經過一段時間是否還存在
    
    // 1. 寫入 8 個 +1 權重 (假設 STORE 寫入 rs1 和 rs2 到內部 Buffer)
    BN_STORE(w_ones, w_ones);

    // 2. 透過 NOP Loop 干擾 Pipeline
    for(int i=0; i < 200; i++) {
        asm volatile ("nop");
    }

    // 3. 讀取並運算 (BN.SUM8)
    // 輸入兩組 acts_pos (共8個10)，權重全是1 -> 預期 80
    BN_SUM8(res, acts_pos, acts_pos);
    CHECK(res == 80, 200);

    // ============================================================
    // Test 3: Load-Use Hazard Test (Raw Hardware Test)
    // ============================================================
    // 測試 Control Unit 是否能暫停流水線等待 Memory 數據
    
    volatile uint32_t m_act = acts_pos; // 10,10,10,10
    volatile uint32_t m_w   = w_ones;   // 1,1,1,1
    int hazard_res = 0;

    // 強制生成:
    // LW t0, ...
    // LW t1, ...
    // CUSTOM_INSn ..., t0, t1  <-- Hazard 發生點
    asm volatile (
        "lw t0, 0(%1)\n\t"
        "lw t1, 0(%2)\n\t"
        ".insn r 0x0b, 0, 0, %0, t0, t1\n\t" // BN.SUM4
        : "=r" (hazard_res)
        : "r" (&m_act), "r" (&m_w)
        : "t0", "t1" // 告訴編譯器 t0, t1 被我們弄髒了
    );

    CHECK(hazard_res == 40, 300);

    // ============================================================
    // Test 4: Signed Arithmetic Test (新增重要測試)
    // ============================================================
    // 驗證負數乘法與加法是否正確 (2's Complement logic)
    
    // Acts:   10, -5, 20, -10
    // Weight:  1, -1,  1,  -1
    // Calcs:
    // 10 * 1 =  10
    // -5 * -1 =   5
    // 20 * 1 =  20
    // -10 * -1 = 10
    // Sum = 10 + 5 + 20 + 10 = 45
    
    BN_SUM4(res, acts_mix, w_mix);
    CHECK(res == 45, 400);

    // 測試反向結果 (結果為負)
    // Weight: -1, 1, -1, 1
    // Calcs: -10 + (-5) + (-20) + (-10) = -45
    uint32_t w_inv = pack_weights_8bit(-1, 1, -1, 1);
    BN_SUM4(res, acts_mix, w_inv);
    CHECK(res == -45, 401);

    // ============================================================
    // Test 5: Reserved Encoding Test
    // ============================================================
    // 驗證 Reserved (11) 是否被當作 0
    // Acts: 10, 10, 10, 10
    // Weight: 1, Res(99), -1, 1
    // Exp: 10 + 0 - 10 + 10 = 10
    
    uint32_t w_reserved = pack_weights_8bit(1, 99, -1, 1); 
    BN_SUM4(res, acts_pos, w_reserved);
    CHECK(res == 10, 500);

    // ============================================================
    // All Passed
    // ============================================================
    return 777;
}