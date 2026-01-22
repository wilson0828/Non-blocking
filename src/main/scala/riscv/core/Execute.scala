// SPDX-License-Identifier: MIT
// MyCPU is freely redistributable under the MIT License. See the file
// "LICENSE" for information on usage and redistribution of this file.

package riscv.core

import chisel3._
import chisel3.util._
import riscv.core.ALU
import riscv.core.ALUControl
import riscv.Parameters


class Execute extends Module {
  val io = IO(new Bundle {
    val instruction         = Input(UInt(Parameters.InstructionWidth))
    val instruction_address = Input(UInt(Parameters.AddrWidth))
    val reg1_data           = Input(UInt(Parameters.DataWidth))
    val reg2_data           = Input(UInt(Parameters.DataWidth))
    val immediate           = Input(UInt(Parameters.DataWidth))
    val aluop1_source       = Input(UInt(1.W))
    val aluop2_source       = Input(UInt(1.W))
    val csr_read_data       = Input(UInt(Parameters.DataWidth))
    val forward_from_mem    = Input(UInt(Parameters.DataWidth))
    val forward_from_wb     = Input(UInt(Parameters.DataWidth))
    val reg1_forward        = Input(UInt(2.W))
    val reg2_forward        = Input(UInt(2.W))
    val alu_bnrv            = Input(UInt(1.W))
    val mem_stall_input     = Input(Bool())

    val mem_alu_result = Output(UInt(Parameters.DataWidth))
    val mem_reg2_data  = Output(UInt(Parameters.DataWidth))
    val csr_write_data = Output(UInt(Parameters.DataWidth))
    val bnrv_done      = Output(Bool())
    val bnrv_rd     = Output(UInt(5.W))
    val bnrv_result = Output(UInt(32.W))
  })

  val opcode = io.instruction(6, 0)
  val funct3 = io.instruction(14, 12)
  val funct7 = io.instruction(31, 25)
  val uimm   = io.instruction(19, 15)

  val alu      = Module(new ALU)
  val alu_ctrl = Module(new ALUControl)

  alu_ctrl.io.opcode := opcode
  alu_ctrl.io.funct3 := funct3
  alu_ctrl.io.funct7 := funct7
  alu.io.func        := alu_ctrl.io.alu_funct

  val reg1_data = MuxLookup(
    io.reg1_forward,
    io.reg1_data
  )(
    IndexedSeq(
      ForwardingType.ForwardFromMEM -> io.forward_from_mem,
      ForwardingType.ForwardFromWB  -> io.forward_from_wb
    )
  )

  alu.io.op1 := Mux(
    io.alu_bnrv.asBool,
    0.U,
    Mux(
      io.aluop1_source === ALUOp1Source.InstructionAddress,
      io.instruction_address,
      reg1_data
    )
  )

  val reg2_data = MuxLookup(
    io.reg2_forward,
    io.reg2_data
  )(
    IndexedSeq(
      ForwardingType.ForwardFromMEM -> io.forward_from_mem,
      ForwardingType.ForwardFromWB  -> io.forward_from_wb
    )
  )
  alu.io.op2 := Mux(
    io.alu_bnrv.asBool,
    0.U,
    Mux(
      io.aluop2_source === ALUOp2Source.Immediate,
      io.immediate,
      reg2_data
    )
  )

  val bitnet_accel = Module(new SimpleBitNetAccel())
  bitnet_accel.io.rs1_data := reg1_data
  bitnet_accel.io.rs2_data := reg2_data
  

  val bnrv_active  = io.alu_bnrv === ALUBnrvType.Bnrv
  val bnrv_started = RegInit(false.B)
  val bnrv_start   = bnrv_active && !bnrv_started

  when(!bnrv_active) {
    bnrv_started := false.B
  }.elsewhen(bnrv_start) {
    bnrv_started := true.B
  }

  bitnet_accel.io.alu_bnrv := Mux(bnrv_start, 1.U, 0.U)

  bitnet_accel.io.funct7   := io.instruction(31, 25)
  bitnet_accel.io.rd_in    := io.instruction(11, 7)


  io.bnrv_result := bitnet_accel.io.bitnet_result
  val bnrv_done_latched = RegInit(false.B)

when (!bnrv_active) {
  // BN instruction not in EX anymore -> clear
  bnrv_done_latched := false.B
} .elsewhen (bitnet_accel.io.accel_done) {
  // accelerator finished -> latch done high
  bnrv_done_latched := true.B
}

// export latched done to Control
io.bnrv_done := bnrv_done_latched
  io.bnrv_rd     := bitnet_accel.io.bitnet_rd

  
   io.mem_alu_result := MuxLookup(
    io.alu_bnrv,
    alu.io.result
  )(
    IndexedSeq(
      ALUBnrvType.Bnrv      -> io.bnrv_result,
      ALUBnrvType.NoBnrv    -> alu.io.result
    )
  )


  io.mem_reg2_data  := reg2_data
  io.csr_write_data := MuxLookup(
    funct3,
    0.U
  )(
    IndexedSeq(
      InstructionsTypeCSR.csrrw  -> reg1_data,
      InstructionsTypeCSR.csrrc  -> io.csr_read_data.&((~reg1_data).asUInt),
      InstructionsTypeCSR.csrrs  -> io.csr_read_data.|(reg1_data),
      InstructionsTypeCSR.csrrwi -> Cat(0.U(27.W), uimm),
      InstructionsTypeCSR.csrrci -> io.csr_read_data.&((~Cat(0.U(27.W), uimm)).asUInt),
      InstructionsTypeCSR.csrrsi -> io.csr_read_data.|(Cat(0.U(27.W), uimm)),
    )
  )

  // For Debugging
  val debug_counter = RegInit(0.U(32.W))
  debug_counter := debug_counter + 1.U

  when(io.alu_bnrv.asBool) {
    printf(p"Time: ${debug_counter} | [EX] Select: ${io.alu_bnrv} | BitNet_In: ${io.bnrv_result} | ALU_In: ${alu.io.result} | -> MUX_Out: ${io.mem_alu_result}\n")
    printf(p"    [EX-Fwd] Fwd1_Sel: ${io.reg1_forward} (0:No, 1:WB, 2:MEM) | Reg1_In: ${io.reg1_data} | Fwd_MEM: ${io.forward_from_mem} | Fwd_WB: ${io.forward_from_wb} | -> Reg1_Final: ${reg1_data}\n")
    printf(p"    [EX-Fwd] Fwd2_Sel: ${io.reg2_forward} (0:No, 1:WB, 2:MEM) | Reg2_In: ${io.reg2_data} | -> Reg2_Final: ${reg2_data}\n")
  }
}
