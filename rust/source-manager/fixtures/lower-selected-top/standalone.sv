module standalone_child(input logic d, output logic y);
  assign y = d;
endmodule

module standalone_wrapper(input logic d, output logic y);
  standalone_child child(.d(d), .y(y));
endmodule
