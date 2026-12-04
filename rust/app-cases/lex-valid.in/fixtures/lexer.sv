/* banner */
module sample(input logic [7:0] req, output logic ack);
  string label = "ack: \"ready\"";
  assign ack = req[0] && 1'b1;
  property p; @(posedge clk) req |-> ##[1:3] ack; endproperty
  `define JOIN(a,b) `"`a``b`"
endmodule