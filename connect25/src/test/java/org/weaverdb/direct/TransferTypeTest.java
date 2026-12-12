package org.weaverdb.direct;

import org.junit.jupiter.api.Test;
import org.weaverdb.direct.example.JavaFunctionDemoMethods;
import static org.junit.jupiter.api.Assertions.*;

public class TransferTypeTest {

     @Test
     public void testPrimatives() {
         TransferType tt = TransferType.type(Boolean.class);
         assertNotNull(tt);
         tt = TransferType.type(boolean.class);
         assertNotNull(tt);
     }

     @Test
     public void doubleAndSerializableMapToTransferTypes() {
         assertEquals(TransferType.DOUBLE, TransferType.type(Double.class));
         assertEquals(TransferType.DOUBLE, TransferType.type(double.class));
         assertEquals(TransferType.JAVA, TransferType.type(java.io.Serializable.class));
         assertEquals(TransferType.JAVA, TransferType.type(JavaFunctionDemoMethods.PersonInfo.class));
         assertEquals(TransferType.STRING, TransferType.type(String.class));
     }
}
