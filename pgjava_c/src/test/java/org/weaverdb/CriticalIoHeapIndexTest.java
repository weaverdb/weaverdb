/*-------------------------------------------------------------------------
 *
 * CriticalIO heap+index pairing smoke test.
 *
 * Inserts, updates, and deletes through an indexed heap, then checks that
 * index lookups still match the heap after vacuum. This is a lightweight
 * stand-in for the crash harness: if a heap write and its index entries
 * leave different CriticalIO units, the index can diverge after a flush.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb;

import java.util.ArrayList;
import java.util.List;
import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.extension.ExtendWith;

@ExtendWith({InstallNative.class})
public class CriticalIoHeapIndexTest {

    @Test
    public void heapAndIndexStayPairedAcrossDmlAndVacuum() throws Exception {
        try (DBReference conn = DBReferenceManager.connect("test")) {
            conn.execute("create table cio_pair_t (id int4, val varchar(64))");
            conn.execute("create unique index cio_pair_t_id_idx on cio_pair_t (id)");
            for (int i = 1; i <= 48; i++) {
                conn.execute("insert into cio_pair_t (id, val) values (" + i + ", 'v" + i + "')");
            }
            conn.execute("update cio_pair_t set val = 'u' || id where id % 3 = 0");
            conn.execute("delete from cio_pair_t where id % 7 = 0");
            conn.execute("insert into cio_pair_t (id, val) values (100, 'extra')");
            conn.execute("vacuum cio_pair_t");

            List<Integer> heapIds = collectIds(conn, "select id from cio_pair_t order by id");
            Assertions.assertFalse(heapIds.isEmpty(), "heap should retain rows");
            Assertions.assertTrue(heapIds.contains(100), "inserted id=100 must remain");
            Assertions.assertFalse(heapIds.contains(7), "deleted id=7 must be gone");
            Assertions.assertTrue(heapIds.contains(3), "updated id=3 must remain");

            for (Integer id : heapIds) {
                try (Statement s = conn.statement("select id from cio_pair_t where id = " + id)) {
                    Output<Integer> out = s.linkOutput(1, Integer.class);
                    s.execute();
                    Assertions.assertTrue(s.fetch(),
                            "index lookup must find heap id=" + id);
                    Assertions.assertEquals(id.intValue(), out.get().intValue());
                    Assertions.assertFalse(s.fetch(),
                            "exactly one index hit for id=" + id);
                }
            }

            /* Deleted keys must be re-insertable (no stale unique index TID). */
            conn.execute("insert into cio_pair_t (id, val) values (7, 're7')");
            try (Statement s = conn.statement("select id from cio_pair_t where id = 7")) {
                Output<Integer> out = s.linkOutput(1, Integer.class);
                s.execute();
                Assertions.assertTrue(s.fetch(), "reinserted id=7 must be visible via index");
                Assertions.assertEquals(7, out.get().intValue());
            }
        }
    }

    private static List<Integer> collectIds(DBReference conn, String sql) throws Exception {
        List<Integer> ids = new ArrayList<>();
        try (Statement s = conn.statement(sql)) {
            Output<Integer> id = s.linkOutput(1, Integer.class);
            s.execute();
            while (s.fetch()) {
                ids.add(id.get());
            }
        }
        return ids;
    }
}
