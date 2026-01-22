package riscv.core

import chisel3._
import chisel3.util._
import bus._
import bus.AXI4LiteChannels
import riscv.Parameters

class SimpleBitNetAccel extends Module {
  val io = IO(new Bundle {
    val funct7 = Input(UInt(7.W))
    val rs1_data = Input(UInt(32.W))
    val rs2_data = Input(UInt(32.W))
    val bitnet_result = Output(UInt(32.W))
    val alu_bnrv = Input(UInt(1.W))
    
    val rd_in = Input(UInt(5.W))
    
    val bitnet_rd = Output(UInt(5.W))
    val accel_done = Output(Bool())

  })




  // Inputs needs to be latched
  val latched_rd       = RegInit(0.U(5.W))
  val latched_rs1_data = RegInit(0.U(32.W))
  val latched_rs2_data = RegInit(0.U(32.W))

  val weight = Reg(Vec(256, UInt(2.W)))
  val bnSum4_activation = latched_rs1_data.asSInt
  val bnSum8_activation = Cat(latched_rs2_data, latched_rs1_data).asSInt
  val storetobuffer = Cat(latched_rs2_data(7,0), latched_rs1_data(7,0))

  // FSM
  val sIdle :: sCompute_SUM4 :: sCompute_SUM8 :: sDone :: sStore :: Nil = Enum(5) // add sStore state
  val state = RegInit(sIdle)
  

  val i = RegInit(0.U(8.W))  
  val accumulator = RegInit(0.S(32.W))
  
  // For Debugging
  val cycle_count = RegInit(0.U(32.W))
  cycle_count := cycle_count + 1.U


  io.accel_done := false.B
  io.bitnet_rd  := latched_rd
  io.bitnet_result := accumulator.asUInt


  // FSM
  switch(state) {
    is(sIdle) {
      when(io.alu_bnrv === BNRVCore.Active) {
        accumulator := 0.S
        latched_rs1_data := io.rs1_data
        latched_rs2_data := io.rs2_data
        latched_rd := io.rd_in

        printf(p"Time: ${cycle_count} | [BN-LATCH] Latching Inputs! RS1=${io.rs1_data} | RS2=${io.rs2_data}\n")
        switch(io.funct7) {
          is(InstructionsTypeC.Store) {
            state := sStore
          }
          is(InstructionsTypeC.Sum4) {
            state := sCompute_SUM4
          }
          is(InstructionsTypeC.Sum8) {
            state := sCompute_SUM8
          }
        }
      }.otherwise {
        state := sIdle
      }
    }

    is(sStore) { 

      for (idx <- 0 until 8) {
        weight(idx) := (storetobuffer >> (idx * 2))(1, 0)
      }

      

      state := sDone
    }

    is(sCompute_SUM4) {

      val a0 = latched_rs1_data(7,0).asSInt
      val a1 = latched_rs1_data(15,8).asSInt
      val a2 = latched_rs1_data(23,16).asSInt
      val a3 = latched_rs1_data(31,24).asSInt

      val w0 = latched_rs2_data(1,0)
      val w1 = latched_rs2_data(3,2)
      val w2 = latched_rs2_data(5,4)
      val w3 = latched_rs2_data(7,6)

      def contrib(a: SInt, w: UInt): SInt = {
        val out = Wire(SInt(32.W))
        when(w === 1.U) { out := a }        // +1
        .elsewhen(w === 2.U) { out := -a } // -1
        .otherwise { out := 0.S }          
        out
      }
      val c0 = contrib(a0, w0)
      val c1 = contrib(a1, w1)
      val c2 = contrib(a2, w2)
      val c3 = contrib(a3, w3)
      accumulator := c0 + c1 + c2 + c3
      
      state := sDone
    }

    is(sCompute_SUM8) {
      
      /// 8 activations from Cat(latched_rs2_data, latched_rs1_data)
      val a0 = bnSum8_activation(7,0).asSInt
      val a1 = bnSum8_activation(15,8).asSInt
      val a2 = bnSum8_activation(23,16).asSInt
      val a3 = bnSum8_activation(31,24).asSInt
      val a4 = bnSum8_activation(39,32).asSInt
      val a5 = bnSum8_activation(47,40).asSInt
      val a6 = bnSum8_activation(55,48).asSInt
      val a7 = bnSum8_activation(63,56).asSInt

      // 8 weights from buffer
      val w0 = weight(0); val w1 = weight(1);
      val w2 = weight(2); val w3 = weight(3);
      val w4 = weight(4); val w5 = weight(5);
      val w6 = weight(6); val w7 = weight(7);

      def contrib(a: SInt, w: UInt): SInt = {
        val out = Wire(SInt(32.W))
        when(w === 1.U) { out := a }        // +1
        .elsewhen(w === 2.U) { out := -a } // -1
        .otherwise { out := 0.S }          // 0 or reserved
        out
      }
      val c0 = contrib(a0, w0); val c1 = contrib(a1, w1);
      val c2 = contrib(a2, w2); val c3 = contrib(a3, w3);
      val c4 = contrib(a4, w4); val c5 = contrib(a5, w5);
      val c6 = contrib(a6, w6); val c7 = contrib(a7, w7);

      

      accumulator := c0 + c1 + c2 + c3 + c4 + c5 + c6 + c7

      state := sDone
    }

    is(sDone) {
        io.accel_done := true.B
        state := sIdle
      
    }
  }

}
